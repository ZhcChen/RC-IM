/* Chatly 桌面端业务核心（纯 C）公开接口。界面只包含本头文件。约定见 desktop/core/README.md。
 *
 * 线程：除唤醒回调外，所有 cc_* 函数只能在界面线程调用；核心的网络与磁盘 IO 都在自己的后台线程里做。
 * 内存：核心分配的内存只由核心释放；传入的字符串在调用返回前已被复制。 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define CC_CORE_VERSION "0.1.0"

/* 本地错误码（负数）；正数为服务端 HTTP 状态码或业务错误码。 */
enum {
    CC_OK = 0,
    CC_ERR_NETWORK = -1,   /* DNS、TCP、连接中断 */
    CC_ERR_TLS = -2,       /* 证书或 TLS 握手失败 */
    CC_ERR_TIMEOUT = -3,
    CC_ERR_PROTOCOL = -4,  /* 对方数据不符合协议 */
    CC_ERR_ABORTED = -5,   /* 核心退出等原因主动放弃 */
    CC_ERR_HANDSHAKE = -6, /* WebSocket 握手被拒绝 */
    CC_ERR_CLOSED = -7,    /* 连接已关闭 */
    CC_ERR_TOO_BIG = -8,
    CC_ERR_INVALID = -9,   /* 参数无效 */
    CC_ERR_NOMEM = -10,
    CC_ERR_IO = -11,       /* 本地磁盘读写失败 */
    CC_ERR_FORMAT = -12,   /* 本地数据格式不认识（例如更新版本写的数据） */
    CC_ERR_BUSY = -13,     /* 资源被占用（例如账号数据目录已被另一个实例打开） */
    CC_ERR_CORRUPT = -14,  /* 内容校验不符（下载的大小或 SHA-256 与预期不同） */
    CC_ERR_EXPIRED = -15,  /* 签名或下载地址已失效，需重新获取（对象存储 401/403/410） */
    CC_ERR_REJECTED = -16, /* 服务端或对象存储拒绝，且不值得重试（非 2xx，具体状态另行给出） */
};

/* 核心版本与所用系统网络栈，例如 "chatly_core 0.1.0 · net WinHTTP · store 1"（store 为本地存储格式版本）。返回静态字符串。 */
const char *cc_version(void);

typedef struct cc_core cc_core;
typedef uint64_t cc_req; /* 命令请求 ID；0 表示提交失败 */

typedef struct {
    const char *api_base_url; /* https://…，不带结尾 / */
    const char *ws_url;       /* wss://…/ws */
    const char *data_dir;     /* 应用数据目录（UTF-8），可为 NULL（暂不落盘） */
    const char *platform;     /* "macos" | "windows" | "linux" */
    const char *app_version;
    int build_number;
    const char *edition;      /* "normal" | "zh" | "es" */
    const char *ui_language;  /* "zh-Hans" … */
    /* 核心状态或事件有变化时在任意线程（通常是核心后台线程）调用；应尽快返回。
     * 不得同步等待界面线程（如 dispatch_sync / SendMessage），也不得在其中调用任何 cc_* 函数（核心可能持锁调用 wake，
     * 例如扫码登录状态变化时；在里面直接处理事件会自锁），否则会死锁；
     * 典型实现是向界面事件循环投递一个唤醒消息（PostMessage / CFRunLoopWakeUp / glfwPostEmptyEvent）。 */
    void (*wake)(void *user);
    void *wake_user;
} cc_config;

/* 最近一次 cc_core_create 失败的原因（静态字符串）。 */
const char *cc_last_error(void);
cc_core *cc_core_create(const cc_config *cfg);
/* 通知后台线程退出（进行中的网络请求会被放弃）、等待其结束并释放全部内存。 */
void cc_core_destroy(cc_core *core);

/* ---- 事件：命令的一次性结果与提示 ---- */

enum {
    CC_EV_DONE = 1,   /* 命令成功：code 为 HTTP 状态或 0，payload_json 为结果 */
    CC_EV_FAILED = 2, /* 命令失败：code 为 CC_ERR_* 或服务端错误码，message 为原因 */
    CC_EV_PREFS_CHANGED = 3, /* 本机偏好变了：code 为变化字段的 CC_PREF_* 位，req 为 0；新值用 cc_prefs_get 读 */
};

/* 服务端请求失败的类别（022 T070）。CC_EV_FAILED 的 payload_json 为
 * {"fail":N,"kind":"<名称>","status":HTTP 状态或 0,"code":业务错误码或 null,"server_message":服务端说明或 null}，名称见各项注释；
 * server_message 只在服务端错误信封给了说明时才有；事件 message 可能是核心的内部诊断（“HTTP 401”、网络错误原文等），
 * 界面只应显示 server_message（T020/T021 复核登记的核心缺口 1）。
 * 事件 code 依次取：业务错误码（为 0 或超出 int32 时跳过，完整值看 payload）→ 网络层 CC_ERR_* → HTTP 状态。 */
enum {
    CC_FAIL_NONE = 0,
    CC_FAIL_OFFLINE = 1,           /* "offline"：DNS、连接失败、连接中断 */
    CC_FAIL_TIMEOUT = 2,           /* "timeout" */
    CC_FAIL_CANCELLED = 3,         /* "cancelled"：cc_cancel 或核心退出 */
    CC_FAIL_UNAUTHORIZED = 4,      /* "unauthorized"：401 */
    CC_FAIL_FORBIDDEN = 5,         /* "forbidden"：403 */
    CC_FAIL_NOT_FOUND = 6,         /* "not_found"：404 */
    CC_FAIL_SERVER = 7,            /* "server"：5xx */
    CC_FAIL_DECODING = 8,          /* "decoding"：2xx 但正文不是合法 JSON 或缺必需字段 */
    CC_FAIL_INVALID_RESPONSE = 9,  /* "invalid_response"：响应超限、协议错误 */
    CC_FAIL_UPGRADE_REQUIRED = 10, /* "upgrade_required"：426 或业务码 42601，界面应进入强制更新 */
    CC_FAIL_UNKNOWN = 11,          /* "unknown"：其他状态码（含未跟随的 3xx）、TLS 失败、参数无效 */
};

typedef struct {
    uint32_t kind;
    cc_req req;
    int32_t code;
    const char *message;      /* UTF-8，可为空串，不为 NULL */
    const char *payload_json; /* UTF-8 JSON，可为空串，不为 NULL */
} cc_event;

/* 取出全部待处理事件；*out 指向的数组在下一次 cc_events_poll 或 cc_core_destroy 前有效。返回个数。 */
size_t cc_events_poll(cc_core *core, const cc_event **out);

/* 取消一个命令（任意线程可调，不阻塞）：还在排队的直接移出并推送 CC_EV_FAILED（code CC_ERR_ABORTED，kind cancelled）；
 * 正在执行的尽快中止，失败事件同上。已完成（终态事件已推出）或不存在的 req 什么都不做。返回 true 表示找到了这个命令。
 * 注意：正在执行的命令若恰好已经拿到结果，仍可能推出 DONE 或其他失败——以事件为准。
 * 不支持中途取消的命令（cc_diag_ws_echo）正在执行时返回 false。 */
bool cc_cancel(cc_core *core, cc_req req);

/* ---- 登录与会话（T073）----
 * 令牌只在内存，进程退出即失效；界面通过 cc_session_get 读当前会话，generation 变了就重读。
 * 带令牌的请求遇到 401 由核心自动刷新（并发只刷新一次），刷新成功后只自动重放 GET；
 * 刷新被拒（撤销、过期、封禁、账号删除）时清空会话并推送 CC_EV_SESSION_ENDED，界面回到登录页并按 code 提示；
 * 网络、超时、5xx 等暂时失败保持登录。任何请求都可能以 CC_FAIL_UPGRADE_REQUIRED 失败，界面应进入强制更新。 */
/* 会话被动结束：code 为 CC_SESSION_*，req 为 0；payload {"reason":n,"server_message":服务端说明或 null}。
 * message 可能是内部诊断（“HTTP 401”“登录已过期…”），界面只显示 server_message。 */
enum { CC_EV_SESSION_ENDED = 4 };
enum {
    CC_SESSION_REVOKED = 1,         /* 登录已失效（在别处撤销本设备或刷新令牌过期），需重新登录 */
    CC_SESSION_BANNED = 2,          /* 账号被封禁 */
    CC_SESSION_ACCOUNT_DELETED = 3, /* 账号已删除 */
    CC_SESSION_KICKED = 4,          /* 实时连接被服务端终止（1008 / 握手 403 / 刷新后仍 401 / 用户不符），由 cc_auth_end_passive 结束 */
};

typedef struct {
    bool logged_in;
    uint64_t generation; /* 会话、令牌或用户信息每变一次加一 */
    char user_id[64];
    char username[128];
    char nickname[256];
    char avatar_url[1024];
    char avatar_object_key[512];
    char device_id[64];  /* 服务端登记的本机设备 ID */
} cc_session_info;
void cc_session_get(cc_core *core, cc_session_info *out);

/* 账号登录。账号去掉首尾空白并转小写；请求带本机设备名（Mac / Windows）与平台。
 * 成功事件 payload：{"user":{…},"device_id":"…"}（不含令牌）。失败 payload 同 CC_FAIL_*，另有 "stage":"login"；
 * 常见业务码：40004 账号或密码错误（不是会话过期）、40301 封禁、40410 账号已删除、42601 需要升级。 */
cc_req cc_auth_login(cc_core *core, const char *account, const char *password);
/* 注册后立即登录。nickname 可为 NULL 或空（用账号）。成功 payload 同登录。
 * 失败 payload 的 "stage" 为 "register" 或 "login"：注册阶段 40901 = 账号已被占用；注册阶段网络失败（offline / timeout）
 * 时结果不确定（服务端可能已建号），界面应提示稍后直接登录。 */
cc_req cc_auth_register(cc_core *core, const char *account, const char *password, const char *nickname);
/* 重新拉取当前用户（/auth/me），成功后更新会话里的用户信息。成功 payload：用户对象。 */
cc_req cc_auth_me(cc_core *core);
/* 退出：先尽力撤销本机设备（列设备 + 撤销，合计最多 5 秒；失败只记日志），无论结果如何都清空会话。
 * 不会推送 CC_EV_SESSION_ENDED：从调用这一刻起（不是命令开始执行时），排在它前面的命令或别的线程遇到刷新被拒都不再推
 * （本次退出取代被动结束）；调用前已经发生的被动结束照常推。成功 payload：{"revoked":true|false}。 */
cc_req cc_auth_logout(cc_core *core);
/* 被动结束当前会话（界面判定本设备登录已在服务端失效，例如实时连接以 1008 / 403 停止）：停实时连接、清内存会话，按被动结束
 * 收尾——只删草稿，保留会话列表、消息与待发消息缓存（账号下次登录照常恢复），不撤销设备；推送 CC_EV_SESSION_ENDED
 * （code 为 reason）。reason 取 CC_SESSION_*。未登录或 reason 不合法返回 0。只结束提交时的那一代会话：执行前已换会话或
 * 已退出则什么都不做。完成 payload：{"ended":true|false}。 */
cc_req cc_auth_end_passive(cc_core *core, int reason);

/* 用户协议（服务端没有版本号与同意接口，“是否需要重新确认”由本机按内容指纹判断）。
 * 按界面语言加载；离线、超时、5xx 自动重试，最多请求 3 次（间隔 1 s、2 s）。成功 payload：
 * {"title","content"(HTML),"updated_at","configured":bool,"fingerprint":"<sha256 十六进制>"|null,
 *  "accepted":bool（本机已同意的就是这一版）,"updated":bool（本机同意过旧版、这是新版，需要重新确认）}。
 * configured 为 false（服务端未配置或是占位文字）时不能用来授权注册。 */
cc_req cc_agreement_load(cc_core *core);
/* 记录（agreed=true）或撤回本机对某一版协议的同意；按“API 地址 + 语言”分别记录，存 <data_dir>/agreement.json。
 * 同意时 fingerprint 必须是本次运行里 cc_agreement_load 加载到的某个语言的最新一版，否则返回 CC_ERR_INVALID；
 * 撤回时 fingerprint 为 NULL 表示撤回本环境所有语言。同步落盘；失败返回 CC_ERR_IO（内存里仍已记录）。 */
int cc_agreement_set(cc_core *core, const char *fingerprint, bool agreed);

/* ---- 诊断命令（T010 网络栈连通性；业务命令沿用同一套队列与事件） ---- */

/* GET 任意 http(s) 地址。完成事件 payload：{"status":200,"bytes":2,"ms":12.3,"body_prefix":"ok"} */
cc_req cc_diag_http_get(cc_core *core, const char *url);
/* 经请求框架（统一请求头、错误分类、信封解析）GET 一个 API 路径（以 / 开头，相对 api_base_url；bearer 可为 NULL）。
 * 完成事件 payload：{"status":200,"ms":12.3,"payload":<信封里的 data / item / 根>}；失败见 CC_FAIL_*。 */
cc_req cc_diag_api_get(cc_core *core, const char *path, const char *bearer);
/* 连接 ws(s) 地址：握手 → 发送一条文本 → 等待第一条服务端文本（最多 5 秒）→ 正常关闭。
 * 系统网络栈不提供控制帧 ping 接口（Windows WinHTTP 没有），连通性以应用层往返为准。
 * 完成事件 payload：{"connect_ms":…,"first_text_ms":…,"first_text":"…","close_code":0,"close_result":-7}
 * close_code 是对方关闭帧里的状态码（没收到为 0）；close_result 是我方关闭握手的结果
 * （0 对方回了关闭帧；CC_ERR_CLOSED 对方直接断开——生产 API 当前如此；其他负数为网络错误或超时）。 */
cc_req cc_diag_ws_echo(cc_core *core, const char *url, const char *text);

/* ---- 日志（T085）：核心与界面共用，线程安全 ----
 * 文件 <dir>/chatly-YYYYMMDD.log（当天超过 10 MB 续写 chatly-YYYYMMDD-1.log …），保留 30 天、总量不超过 200 MB。
 * 每行写入前统一脱敏（令牌、密码、消息正文、手机号），调用方不必自己处理。 */
enum { CC_LOG_DEBUG = 0, CC_LOG_INFO = 1, CC_LOG_WARN = 2, CC_LOG_ERROR = 3 };
/* 打开日志目录（不存在则创建）并清理过期文件；再次调用切换目录。未打开时 cc_log 什么都不做。
 * 一个目录同时只给一个进程写：另一个进程已打开时返回 CC_ERR_BUSY（此时日志处于未打开状态）。 */
int cc_log_open(const char *dir);
void cc_log_close(void);
void cc_log(int level, const char *tag, const char *fmt, ...)
#if defined(__GNUC__) || defined(__clang__)
    __attribute__((format(printf, 3, 4)))
#endif
    ;
/* 把最近 days 天（1–30）的日志打包成 zip（logs/ 下原文件名 + info.txt），写到 zip_path。 */
int cc_log_export_zip(const char *zip_path, int days);

/* ---- 本机偏好（T086）：应用级，存 <data_dir>/prefs.json；任意线程可调用 ----
 * 读取宽松：文件不存在或损坏时用默认值（损坏的改名为 prefs.json.bad），单个字段不合法只影响该字段，
 * 不认识的键原样保留；文件存在但读不了时这次运行只改内存、不覆盖原文件。一个 data_dir 只给一个进程用。
 * 代理改动立即生效：之后提交的请求按新设置走，已在进行中的照常跑完；已建立的 WebSocket 长连接仍走旧设置，
 * 断开重连随 WS 会话（T076）接入。非手动模式下只改主机或端口不会重建网络会话。账号级偏好（自动翻译、会话本地状态）见文末 cc_user_prefs_*。 */
enum { CC_THEME_SYSTEM = 0, CC_THEME_LIGHT = 1, CC_THEME_DARK = 2 };
enum { CC_FONT_SMALL = 0, CC_FONT_STANDARD = 1, CC_FONT_LARGE = 2, CC_FONT_XLARGE = 3 }; /* 13/15/17/19 pt */
enum { CC_SEND_ENTER = 0, CC_SEND_MOD_ENTER = 1 }; /* 回车发送 / ⌘或 Ctrl+回车发送 */
enum { CC_PROXY_MODE_AUTO = 0, CC_PROXY_MODE_MANUAL = 1, CC_PROXY_MODE_DIRECT = 2 }; /* 跟随系统 / 手动 HTTP / 直连 */
enum {
    CC_PREF_LANGUAGE = 1u << 0,
    CC_PREF_THEME = 1u << 1,
    CC_PREF_ACCENT = 1u << 2,
    CC_PREF_FONT = 1u << 3,
    CC_PREF_PROXY = 1u << 4,
    CC_PREF_SEND_KEY = 1u << 5,
    CC_PREF_RESIDENT = 1u << 6,
    CC_PREF_NOTIFY = 1u << 7, /* 通知、提示音、角标、Dock 跳动中任意一项 */
    CC_PREF_DOWNLOAD_DIR = 1u << 8,
    CC_PREF_MENU_BAR = 1u << 9, /* macOS 菜单栏图标开关 */
    CC_PREF_AUTO_DOWNLOAD = 1u << 10, /* 自动下载矩阵或大小上限（022 T050） */
    CC_PREF_EMOJI_ANIM = 1u << 11, /* 大表情动画开关 */
    CC_PREF_TYPING_STATUS = 1u << 12, /* 向对方显示“正在输入”的开关 */
};

typedef struct {
    char language[16];   /* 界面语言（"es"、"zh-Hans" …），空串跟随系统 */
    int theme;           /* CC_THEME_* */
    char accent[16];     /* 主色：telegram、chatly、violet、pink、orange、green、indigo、rose、graphite */
    int font_scale;      /* CC_FONT_* */
    int proxy_mode;      /* CC_PROXY_MODE_*；手动时 proxy_host 与 proxy_port（1–65535）必填 */
    char proxy_host[256]; /* 主机名、IPv4 或 [IPv6]，不含端口 */
    int proxy_port;
    int send_key;        /* CC_SEND_* */
    bool resident;       /* 关闭窗口后驻留托盘/菜单栏 */
    bool notify;         /* 新消息通知 */
    bool notify_preview; /* 通知里显示正文 */
    bool notify_sound;
    bool group_mentions_only; /* 群聊只在被 @ 时通知 */
    char notify_sound_name[16]; /* system、drop、bell、tap */
    bool badge_count;
    bool badge_include_muted;
    bool dock_bounce;    /* macOS 新消息时 Dock 图标跳动 */
    char download_dir[1024]; /* 空串用系统下载目录；否则为绝对路径 */
    bool menu_bar_icon;  /* macOS 在菜单栏显示图标（默认开；Windows 托盘不受影响） */
    /* 自动下载（022 T050）：收到新消息时按“媒体类型 × 私聊/群聊”决定是否自动下载附件，见 cc_auto_download_should。
     * 默认：图片、语音私聊与群聊都开；视频、文件只私聊开。 */
    bool auto_dl[4][2];  /* [CC_AD_IMAGE…CC_AD_FILE][0 私聊, 1 群聊] */
    int auto_dl_max_mb;  /* 单个附件大小上限（MB，1–4096）；默认 20；0 不限 */
    bool emoji_anim;     /* 播放大表情动画（默认开；关闭后显示静态图。本机偏好） */
    bool typing_status;  /* 向对方发送“正在输入”（默认开；服务端没有对应设置，同 iOS / Android 存本机偏好；关闭时不发送） */
} cc_app_prefs;
enum { CC_AD_IMAGE = 0, CC_AD_VOICE = 1, CC_AD_VIDEO = 2, CC_AD_FILE = 3 };

void cc_prefs_defaults(cc_app_prefs *out);
void cc_prefs_get(cc_core *core, cc_app_prefs *out);
/* 不建核心读取 <data_dir>/prefs.json 里保存的偏好（启动时先算请求头语言再建核心用）：只读、不改名损坏文件、不落盘。
 * 返回 0 读到；1 没有保存过；CC_ERR_FORMAT 文件损坏或超限；其他为读不了。非 0 时 out 为默认值。 */
int cc_prefs_peek(const char *data_dir, cc_app_prefs *out);
/* 运行中设定请求头语言（X-App-Lang / Accept-Language，也决定用户协议加载哪种语言），任意线程可调、下一个请求生效。
 * tag 为 BCP 47 写法（字母、数字、- _，少于 16 字节）。设过之后由界面决定（保存的语言偏好变化不再自动改请求头）；
 * 界面应把版本策略、保存的偏好与系统语言算出的实际界面语言传进来。参数不合法返回 CC_ERR_INVALID。 */
int cc_core_set_language(cc_core *core, const char *tag);
/* 整体写入：任何字段不合法返回 CC_ERR_INVALID 且不改动；有变化时推送 CC_EV_PREFS_CHANGED。
 * 同步落盘（数毫秒），不要每帧调用。落盘失败返回 CC_ERR_IO（内存不足 CC_ERR_NOMEM），但新值已生效
 * （事件照样推送），下次写入时重试落盘。 */
int cc_prefs_set(cc_core *core, const cc_app_prefs *in);

/* ---- 记住账号与记住密码（T075，规则同 018 FR-013 / desktop-macos RememberedPasswords.swift）----
 * 按 API 环境（主机 + 地址里写明的端口）隔离，存 <data_dir> 下两个文件，文件只给当前用户读写
 * （macOS 0600，Windows 受保护 DACL 只有当前用户；临时文件 + 原子替换）。不使用钥匙串。
 * 密码按 "plain1:" + base64(JSON {"c":context,"s":密码}) 保存，context 为
 * "redcode-im/remembered-password/v1/<环境>/<账号>"：这只是编码、不是加密，换账号或环境取不出来。
 * 账号一律去首尾 Unicode 空白（同 Swift .whitespacesAndNewlines）并把 ASCII 字母转小写（同 cc_auth_login）。
 * 文件不存在、损坏、版本或环境不符时当作什么都没记住；单个密码被改坏时读取返回 false 并把它删掉。
 * 文件存在却读不了（权限、I/O、共享冲突，或判断不了是否存在）或加载时内存不足：这次打开里的修改只在内存生效，
 *   写盘一律返回 CC_ERR_IO / CC_ERR_NOMEM（重试、内存里无事可做的清除或忘记也一样），不覆盖文件；
 *   应用下次启动时重新读（短暂占用也要等重启）。
 * 启动时读入内存，查询不做 IO。修改在锁内同步落盘（含 fsync，macOS F_FULLFSYNC 可能几十毫秒），
 * 只在登录成功、用户点选等低频时机调用，不要每帧调用；这一节的函数内部加锁，也可以在后台线程调用。
 * 返回值：0；参数不合法 CC_ERR_INVALID；内存不足 CC_ERR_NOMEM；落盘失败 CC_ERR_IO（内存里已生效）。
 * 登录成功后是否记录 / 保存由界面决定（参照 Swift MacAuthFormModel）：
 * 登录成功 → cc_remembered_record；勾选记住密码时 cc_remembered_password_save，否则 cc_remembered_password_clear。 */
#define CC_REMEMBERED_MAX 10 /* 历史账号最多保留个数 */
typedef struct {
    char username[128];      /* 规范化后的账号 */
    char display_name[256];  /* 昵称，可为空串；列表显示时昵称优先 */
    char avatar_url[1024];   /* 可为空串 */
    int64_t last_login_ms;   /* Unix 毫秒 */
    bool has_password;       /* 保存了密码（菜单里显示锁图标用，不解码） */
} cc_remembered_account;

/* 历史账号按最近登录倒序复制到 out（最多 cap 个，out 可为 NULL），返回总个数（≤ CC_REMEMBERED_MAX）。 */
size_t cc_remembered_list(cc_core *core, cc_remembered_account *out, size_t cap);
/* 登录成功后记录（同名账号更新时间与资料并排到最前）；display_name、avatar_url 可为 NULL，超长按 UTF-8 截断。
 * 账号为空、非法 UTF-8 或规范化后超过 127 字节返回 CC_ERR_INVALID。超过 CC_REMEMBERED_MAX 时挤掉最旧的一个，连同其密码。 */
int cc_remembered_record(cc_core *core, const char *account, const char *display_name, const char *avatar_url);
/* 从历史里删除该账号，连同其保存的密码。 */
int cc_remembered_forget(cc_core *core, const char *account);
/* 用户上次对“记住密码”的选择：-1 从未选择、0 否、1 是。 */
int cc_remember_password_pref(cc_core *core);
int cc_remember_password_set_pref(cc_core *core, bool remember);
/* 该账号是否保存了密码（不解码）。 */
bool cc_remembered_password_has(cc_core *core, const char *account);
/* 取出保存的密码到 out（cap 字节，含结尾 0）。没有、放不下、内存不足或已损坏返回 false 且 out 为空串；
 * 只有确认损坏时才删掉该条。用完请把 out 清零。 */
bool cc_remembered_password_get(cc_core *core, const char *account, char *out, size_t cap);
/* 保存密码（1–1024 字节合法 UTF-8；否则 CC_ERR_INVALID）。每个环境最多 64 个，满了淘汰最早加入且不在历史列表里的一个。 */
int cc_remembered_password_save(cc_core *core, const char *account, const char *password);
/* 删除该账号保存的密码（没有也算成功）。 */
int cc_remembered_password_clear(cc_core *core, const char *account);

/* 默认数据目录（作为 cc_config.data_dir）：正式版与 dev 版分开，都不与 Flutter 版、desktop-macos .dev 实例重合；
 * 环境变量 CHATLY_DATA_DIR 非空时直接用它。只算路径，不创建目录。放不下返回 CC_ERR_TOO_BIG，取不到主目录 CC_ERR_IO。
 *   macOS   正式 ~/Library/Application Support/com.redcode.redcodeImDesktop/cui，dev …/com.redcode.redcodeImDesktop.cui-dev
 *   Windows 正式 %APPDATA%\com.redcode\Chatly\cui，dev %APPDATA%\Chatly-cui-dev */
int cc_default_data_dir(bool dev, char *out, size_t cap);

/* ---- 账号级本机偏好（T078，接 T086 的账号目录 prefs.dat）：登录后可用 ----
 * 登录成功后核心打开该账号的本地数据；手动退出或会话被动结束时关闭。未登录（或账号数据打不开，例如另一个实例
 * 占用同一账号）时读写都返回 CC_ERR_CLOSED。写入只改内存并排进存储线程落盘，不等磁盘，可以在界面线程调用；
 * 有变化时推送 CC_EV_USER_PREFS_CHANGED（req 为 0，code 为 CC_USER_PREF_* 位，会话状态变化时 message 为 room_id）。
 * 退出登录不删偏好（草稿与缓存会删，见 desktop/core/src/db.h）。 */
enum { CC_EV_USER_PREFS_CHANGED = 16 };
enum { CC_USER_PREF_TRANSLATE = 1u << 0, CC_USER_PREF_CHAT_STATE = 1u << 1 };

typedef struct {
    bool auto_translate;
    char translate_lang[16]; /* 自动翻译目标语言（"es"、"zh-Hans" …），空串跟随界面语言 */
} cc_user_prefs;

/* 未登录时 out 为默认值并返回 CC_ERR_CLOSED。 */
int cc_user_prefs_get(cc_core *core, cc_user_prefs *out);
/* 语言不合法返回 CC_ERR_INVALID 且不改动。 */
int cc_user_prefs_set(cc_core *core, const cc_user_prefs *in);
/* 会话本地状态：每个会话一段由界面定义的 JSON 对象（例如 {"collapsed":true}）。
 * get 把 JSON 复制进 buf 并返回字节数（不含结尾 0）；没有为 0（buf 为空串）；buf 放不下返回 CC_ERR_TOO_BIG
 * （单条上限 16 KiB，buf 给 16 KiB + 1 一定够）。
 * set 传 NULL 删除；不是对象或超过 32 层返回 CC_ERR_INVALID，单条超过 16 KiB 或总量超过 4 MiB 返回 CC_ERR_TOO_BIG。 */
int cc_chat_state_get(cc_core *core, const char *room_id, char *buf, size_t cap);
int cc_chat_state_set(cc_core *core, const char *room_id, const char *json);

/* ---- WebSocket 会话（T076）----
 * 两个通道：CC_WS_SESSION（登录后的实时推送，鉴权、心跳、退避重连）与 CC_WS_QR（扫码登录用的匿名连接）。
 * 下面三种事件的 req 字段都是通道号（不是命令 ID）。
 * 退出（cc_auth_logout）与会话被动结束（CC_EV_SESSION_ENDED）时核心自动停止 CC_WS_SESSION；切换代理后自动重连。 */
enum {
    CC_EV_WS_STATE = 5,  /* 连接状态变化：code 为 CC_WS_STATE_*；message 为原因（可为空）；
                          * payload {"state":"…","attempt":n,"delay_ms":n,"stop":CC_WS_STOP_*,"close_code":n,"error":CC_ERR_*} */
    CC_EV_WS_EVENT = 6,  /* 服务端推送：code 为 cc_ws_event_kind（chatly_model.h 的 CC_WSE_*）；payload 为服务端原文 JSON。
                          * 按到达顺序逐条推送；authed、pong 不推送，未知 type 只计入 cc_ws_status.unknown_events */
    CC_EV_WS_RESYNC = 7, /* 就绪：code 1 表示是重连（断线期间的事件可能漏收，需要补拉），0 表示本轮第一次连上 */
};
enum { CC_WS_SESSION = 1, CC_WS_QR = 2 };
enum {
    CC_WS_STATE_STOPPED = 0,        /* 未运行；cc_ws_status.stop_reason 说明原因 */
    CC_WS_STATE_CONNECTING = 1,     /* 握手中 */
    CC_WS_STATE_AUTHENTICATING = 2, /* 已连上，等 authed（或正在刷新令牌） */
    CC_WS_STATE_READY = 3,          /* 就绪：可收推送 */
    CC_WS_STATE_WAITING = 4,        /* 断开后退避等待；attempt 为连续失败次数，delay_ms 为本次等待 */
};
enum {
    CC_WS_STOP_NONE = 0,          /* 没启动过 */
    CC_WS_STOP_REQUESTED = 1,     /* cc_ws_stop / cc_ws_qr_stop */
    CC_WS_STOP_LOGOUT = 2,        /* 退出登录 */
    CC_WS_STOP_SESSION = 3,       /* 会话已结束或已换账号（会话结束另有 CC_EV_SESSION_ENDED） */
    CC_WS_STOP_USER_MISMATCH = 4, /* authed 的用户与当前会话不符 */
    CC_WS_STOP_UNAUTHORIZED = 401, /* 刷新令牌后仍被拒 */
    CC_WS_STOP_FORBIDDEN = 403,   /* 握手 403 */
    CC_WS_STOP_UPGRADE = 426,     /* 握手 426：客户端版本过低，界面应进入强制更新 */
    CC_WS_STOP_POLICY = 1008,     /* 服务端以 1008 关闭：设备被撤销、账号被封禁或注销、在别处强制下线（message 为服务端说明） */
};
enum { CC_WS_NOW_RESUMED = 1, CC_WS_NOW_NETWORK = 2 };
/* 事件队列里最多积压这么多条 CC_EV_WS_EVENT（界面一直不调 cc_events_poll 时）；超出的丢弃，
 * 每个通道每批补一条 CC_EV_WS_RESYNC（code 1）提示需要补拉 */
enum { CC_WS_EVENT_QUEUE_MAX = 4096 };

typedef struct {
    int state;           /* CC_WS_STATE_* */
    int stop_reason;     /* CC_WS_STOP_*（state 为 STOPPED 时有意义） */
    int attempt;         /* 连续失败次数（就绪后清零） */
    uint32_t delay_ms;   /* WAITING 时本次等待 */
    int close_code;      /* 最近一次对方关闭帧的码（没有为 0） */
    int error;           /* 最近一次失败的 CC_ERR_*（或握手的 HTTP 状态取正值），没有为 0 */
    uint64_t connects;   /* 握手成功次数 */
    uint64_t events;     /* 已分发的推送数 */
    uint64_t unknown_events; /* 不认识的 type（已丢弃） */
    uint64_t bad_frames; /* 不是 JSON 对象、没有 type 或二进制帧（已丢弃） */
    char conn_id[64];    /* authed 里的连接 ID */
    char message[256];   /* 最近的原因说明 */
} cc_ws_status;

/* 开始登录后的实时连接（之后断线自动重连）。未登录或没配 ws_url 返回 CC_ERR_INVALID；已在运行时什么都不做；
 * 已停止（含 401/403/426/1008）后再调用会重新开始。 */
int cc_ws_start(cc_core *core);
void cc_ws_stop(cc_core *core);
/* 立即重连（任意线程可调，不阻塞）：CC_WS_NOW_RESUMED（睡眠唤醒）断开重连；CC_WS_NOW_NETWORK（网络变化）已就绪时先发 ping
 * 探测、8 秒内无响应再重连。两种都会结束退避等待并把退避计数清零；作用于两个通道；已停止的不会重新开始。 */
void cc_ws_reconnect_now(cc_core *core, int why);
/* App 前后台（presence）；默认前台。 */
void cc_ws_set_foreground(cc_core *core, bool foreground);
/* 扫码登录：用匿名连接订阅 qr_id（UUID），推送以 CC_EV_WS_EVENT（req = CC_WS_QR，code = CC_WSE_QR_STATUS_CHANGED）送达；
 * 再次调用换订阅。不是 UUID 返回 CC_ERR_INVALID。不用时调 cc_ws_qr_stop。 */
int cc_ws_qr_subscribe(cc_core *core, const char *qr_id);
void cc_ws_qr_stop(cc_core *core);
/* 读通道当前状态（任意线程可调）。 */
void cc_ws_status_get(cc_core *core, int channel, cc_ws_status *out);


/* ---- 视图快照（T079）----
 * 界面只读快照、只发命令：核心把会话列表与时间线窗口装配成不可变、引用计数的快照并发布，每次发布代号递增。
 * 界面每帧先比代号（cc_views_generation、cc_chat_list_generation 是无锁原子读；cc_timeline_generation 只持很短的锁），
 * 先读 cc_views_generation、变了再读子代号：核心保证看到新的 views 代号时，对应的子代号也已经是新的，
 * 变了才 release 旧的、acquire 新的；acquire 只在短锁内拿指针并加引用，之后读字段不持锁，快照内容不会再变。
 * 本节函数任意线程可调用；快照不引用核心，release 可在任何线程、cc_core_destroy 之后调用（不得重复 release）。
 * 退出登录、会话被动结束或换账号时全部快照撤下（代号递增，acquire 返回 NULL）；界面已持有的照常有效直到 release。
 * 字段取值与 chatly_model.h 一致（字符串 UTF-8、可缺省的为 NULL），内存属于快照。 */
#include "chatly_mention.h"
#include "chatly_model.h"

enum { CC_VIEW_SRC_NONE = 0, CC_VIEW_SRC_CACHE = 1, CC_VIEW_SRC_SERVER = 2 }; /* 数据来源：本地缓存 / 服务端已校验 */
enum {                                  /* 快照级状态位 */
    CC_VIEW_LOADING = 1u << 0,          /* 正在向服务端同步（T080/T081 填） */
    CC_VIEW_LOADING_OLDER = 1u << 1,    /* 时间线：正在加载更早的 */
    CC_VIEW_LOADING_NEWER = 1u << 2,    /* 时间线：正在加载更新的 */
    CC_VIEW_STALE = 1u << 3,            /* 缓存还没被服务端确认（断线、刚启动） */
};
enum { CC_CHAT_ROW_DRAFT = 1u << 0, CC_CHAT_ROW_ARCHIVED = 1u << 1, CC_CHAT_ROW_TYPING = 1u << 2 };
enum { CC_DELIVERY_SENT = 0, CC_DELIVERY_SENDING = 1, CC_DELIVERY_FAILED = 2, CC_DELIVERY_UNCERTAIN = 3 };
enum { CC_RECEIPT_NONE = 0, CC_RECEIPT_SENT = 1, CC_RECEIPT_READ = 2 }; /* 会话列表行“本人末条”的勾：不显示 / 单勾 / 双勾 */
enum { CC_TL_GAP_BEFORE = 1u << 0, CC_TL_ANCHOR = 1u << 1 }; /* 与前一条之间有缺口（T081 缺口检测） / 跳转锚点 */
#define CC_VIEW_DRAFT_PREVIEW 160 /* 草稿摘要最多字节数（首行、去首尾空白、按 UTF-8 截断） */

typedef struct {
    cc_chat chat;      /* 服务端会话（解码后） */
    int64_t pos;       /* 列表位置（服务端顺序，rows 已按它排好） */
    uint32_t flags;    /* CC_CHAT_ROW_* */
    const char *draft; /* 草稿摘要，没有为 NULL */
    /* 本机发送状态（T030）：晚于 chat.last_message 的本地待发行中最新一条的 CC_DELIVERY_*（SENDING / FAILED / UNCERTAIN），
     * 没有时为 CC_DELIVERY_SENT（按 last_message 显示）。待发行状态变化时快照随之重新发布。 */
    int last_delivery;
    /* 待发预览：有晚于 chat.last_message 的本地待发行时，是其中最新一条（就是 last_delivery 说的那一条）的摘要，否则 NULL。
     * 非 NULL 时行的预览、类型、时间、发送者都按它显示（发送者是本人，群聊不加他人前缀），chat.last_message 保持服务端原样
     * （只在 pending 为 NULL 时显示）。字段口径同服务端 last_message：id 为本地 ID（local-…）；content 按服务端摘要规则生成
     * （文字原文，图片/视频/语音/文件分别为 [图片]/[视频]/[语音]/[文件]，空格相连，都为空时 [消息]）；created_at 为本地时间；
     * is_sticker 恒为 false。待发行发送成功（服务端回执落地）或删除后，下一次发布即变回 NULL。 */
    const cc_message_preview *pending;
    /* 本人末条的勾（CC_RECEIPT_*，同 Android 会话列表 outgoingRead）：pending 非 NULL、没有末条或末条不是本人发的为 NONE；
     * 否则他人已读到它为 READ（本次登录收到的他人 message_read 水位不早于末条 created_at——私聊即对方、群聊任一他人——
     * 或本次登录写入本地缓存的服务端行里这条的 status 为 "read"），不然为 SENT。水位前进（CC_EV_READ_PEER）时快照随之重新发布。
     * 列表接口不带对方已读状态：刚登录（含重启）时为 SENT，直到收到水位推送或打开会话取回历史。
     * 本次登录收到 user_settings_update 说本人关了已读回执（read_receipts_enabled:false）后一律 SENT（服务端此时
     * 不再投递 message_read、历史回 sent），重新打开后恢复按上面判断。 */
    int last_receipt;
} cc_chat_row;

typedef struct {
    uint64_t generation;
    int source;              /* CC_VIEW_SRC_* */
    uint32_t flags;          /* CC_VIEW_* */
    int32_t error;           /* 最近一次同步失败的 CC_ERR_* 或服务端码，0 表示没有（T080 填） */
    int64_t validated_at_ms; /* 服务端最近一次整表确认的时间，0 表示从未 */
    const cc_chat_row *rows;
    size_t count;
    size_t skipped;          /* 解码失败而跳过的行 */
    int64_t unread_total;    /* 全部会话 unread_count 之和 */
    int64_t unread_unmuted;  /* 不含 is_muted 会话的 unread_count 之和 */
    int32_t unread_chats;    /* unread_count > 0 或 marked_unread 的会话数 */
    const char *folders_json; /* 会话分组原文 JSON（T080 填），没有为 NULL */
} cc_chat_list_view;

typedef struct {
    cc_message msg;
    int64_t sort_us;       /* created_at 微秒（排序键） */
    int delivery;          /* CC_DELIVERY_*：本地待发行的发送状态，服务端行为 SENT */
    const char *local_id;  /* 待发行或由待发行合并来的服务端行：本地 ID；否则 NULL */
    uint32_t flags;        /* CC_TL_* */
} cc_timeline_item;

typedef struct {
    uint64_t generation;
    const char *room_id;
    int source;
    uint32_t flags;
    int32_t error;
    int64_t validated_at_ms;
    bool has_more_before;  /* 窗口最旧一条之前还有更早的 */
    bool has_more_after;   /* 窗口最新一条之后还有更新的（跳转 around_id 后） */
    const char *anchor_id; /* 跳转锚点消息 ID，没有为 NULL */
    const cc_timeline_item *items; /* 按 (sort_us, id) 升序 */
    size_t count;
    size_t skipped;
    size_t pending;        /* 其中待发行条数 */
} cc_timeline_view;

/* 任何视图有发布、关闭或撤下时递增；core 为 NULL 返回 0。 */
uint64_t cc_views_generation(cc_core *core);
/* 当前会话列表快照（引用 +1），还没有为 NULL。用完 cc_chat_list_release。 */
const cc_chat_list_view *cc_chat_list_acquire(cc_core *core);
uint64_t cc_chat_list_generation(cc_core *core); /* 没有快照为 0 */
void cc_chat_list_release(const cc_chat_list_view *view); /* NULL 什么都不做 */
/* 某个会话的时间线窗口快照；同上。 */
const cc_timeline_view *cc_timeline_acquire(cc_core *core, const char *room_id);
uint64_t cc_timeline_generation(cc_core *core, const char *room_id);
void cc_timeline_release(const cc_timeline_view *view);
/* 离开会话：撤下它的时间线快照（已持有的照常有效）。之后才完成的、更早提交的加载不会把它放回来。
 * 核心最多同时保留 16 个会话的时间线，超出时淘汰：先在界面没有持有快照的会话里淘汰最久未用的，都被持有时淘汰最久未用的
 * （acquire 与 cc_timeline_generation 都算用）。界面持有正在看的会话的快照、每帧对它调用 cc_timeline_generation，它就不会被淘汰。 */
void cc_timeline_close(cc_core *core, const char *room_id);

/* 快照构造（夹具与假核心用，T087 的无头截图；不需要 core 实例，任意线程可调用）：从 JSON 行直接构造一份快照，
 * 返回的引用与 acquire 得到的一样，用同一个 cc_chat_list_release / cc_timeline_release 释放。
 * 解码规则与核心相同：解码失败的行跳过并计入 skipped；行按传入顺序保存；DRAFT 位以 draft 摘要非空为准；
 * 条目 sort_us 为 0 时取消息 created_at（毫秒 × 1000）。generation 原样写进快照（假核心自己递增）。
 * 返回 0；参数不合法（out 为 NULL、generation 为 0、n > 0 而数组为 NULL、room_id 为空或超过 256 字节）CC_ERR_INVALID；内存不足 CC_ERR_NOMEM。 */
typedef struct {
    const char *json;  /* 服务端会话对象（ChatSummary） */
    int64_t pos;
    uint32_t flags;    /* CC_CHAT_ROW_* */
    const char *draft; /* 草稿全文，可为 NULL（快照里只留首行摘要） */
    int last_delivery; /* CC_DELIVERY_*，取值之外按 SENT */
    const char *pending_json; /* 待发预览：本地待发行的消息对象（MessageResponse 形状），可为 NULL；解码失败按 NULL。
                               * 结构体会在末尾追加字段：调用方先整体置零（memset 或 {0} 初始化）再填，不要逐字段赋值留下未初始化的 */
    int last_receipt;  /* CC_RECEIPT_*，取值之外按 NONE；pending 非 NULL 时恒为 NONE */
} cc_chat_row_in;
typedef struct {
    int source;
    uint32_t flags;
    int32_t error;
    int64_t validated_at_ms;
    const char *folders_json; /* 可为 NULL */
} cc_chat_list_meta;
typedef struct {
    const char *json;     /* 消息对象（MessageResponse） */
    int64_t sort_us;      /* 0 = 取 created_at */
    int delivery;         /* CC_DELIVERY_* */
    const char *local_id; /* 可为 NULL */
    uint32_t flags;       /* CC_TL_* */
} cc_timeline_item_in;
typedef struct {
    int source;
    uint32_t flags;
    int32_t error;
    int64_t validated_at_ms;
    bool has_more_before, has_more_after;
    const char *anchor_id; /* 可为 NULL */
} cc_timeline_meta;
/* meta 可为 NULL（全部取 0）。 */
int cc_chat_list_view_create(const cc_chat_row_in *rows, size_t n, const cc_chat_list_meta *meta, uint64_t generation,
                             const cc_chat_list_view **out);
int cc_timeline_view_create(const char *room_id, const cc_timeline_item_in *items, size_t n, const cc_timeline_meta *meta,
                            uint64_t generation, const cc_timeline_view **out);

/* 从本地缓存装配并发布（后台线程读盘，不做网络同步；网络同步见 T080/T081）。
 * 成功事件 payload：{"generation":N,"count":n,"skipped":n}；generation 为 0 表示期间已撤下（退出登录）或已有更新的快照，
 * 本次结果作废。未登录或账号数据没打开时以 CC_ERR_CLOSED 失败。limit 为 0 时取 50，最多 500。 */
cc_req cc_chat_list_load_cached(cc_core *core);
cc_req cc_timeline_load_cached(cc_core *core, const char *room_id, size_t limit);

/* ---- 编译版本与账号权益（T017）----
 * 编译版本（CMake RC_EDITION=normal|zh|es → cc_build_edition；cc_config.edition 非 NULL 时以它为准，未知值按 normal 并记日志）
 * 只决定语言规则与包名尾缀（同 desktop-macos AppEditionPolicy）；不发 X-App-Edition，中文特供能力一律读账号权益。
 * 账号权益来自 GET /users/me/entitlements 与 WS entitlements_update（data 与 GET 响应体相同）。规则：
 *   - fail closed：登录后、拿到服务端权益之前，响应或推送解析失败，越过 next_change_at，退出或会话结束——全部按未开通；
 *     认识的键取值不合法时该项按未开通；不认识的键忽略（不会开启任何功能）。不从本机缓存恢复“已开通”。
 *   - 拉取时机：登录成功、WS 就绪（含重连）、收到不带合法 data 的 entitlements_update、到达 next_change_at、cc_entitlements_refresh。
 *     网络、超时、5xx 失败保留本次登录内上次的有效结果（到期仍按未开通）；403 与 404（旧服务端没有该接口）按未开通。
 *   - 收窄擦除：撤回原文 / 对方清空保留（CC_FEAT_VIEW_RECALLED、CC_FEAT_PEER_HISTORY_VIEW）任一项由开通变为未开通，
 *     或服务端确认其中一项未开通（本次登录内每种组合做一次），核心擦除本账号缓存里不再允许保留的已删除消息原文
 *     （正文、分片、附件、置顶标记）及其翻译缓存，会话表末条预览命中时清空正文并标 "retained_purged":true，并立即压实日志
 *     （旧记录里的原文不留在磁盘上）。擦除失败按 2 s / 15 s / 60 s 重试。
 * 变化时推送 CC_EV_ENTITLEMENTS_CHANGED：code 为变化的功能位（1u << CC_FEAT_*），req 为 0；payload
 * {"known":bool,"features":位,"narrowed":位,"reason":"login|fetch|event|expired|reset|invalid","version":"…","purged":擦除条数}。
 * 擦除完成后另推一条（reason "purged"，code 0）。 */
enum { CC_EV_ENTITLEMENTS_CHANGED = 24 };
enum { CC_EDITION_NORMAL = 0, CC_EDITION_ZH = 1, CC_EDITION_ES = 2 };
enum { CC_SEND_TR_OFF = 0, CC_SEND_TR_OPTIONAL = 1, CC_SEND_TR_FORCED = 2 };
enum {
    CC_FEAT_VIEW_RECALLED = 0,               /* msg.view_recalled：撤回、为对方删除的消息保留原文（服务端强制） */
    CC_FEAT_PEER_HISTORY_VIEW = 1,           /* chat.peer_history_view：对方清空/删聊天/删好友后本侧保留并提示，可读 peer-events */
    CC_FEAT_RETAINS_DELETED = 2,             /* 上两项任一：显示“保留原文”相关界面 */
    CC_FEAT_SEND_TRANSLATION = 3,            /* msg.send_translation 不是 off：提供“发送自动翻译” */
    CC_FEAT_SEND_TRANSLATION_LOCKED = 4,     /* msg.send_translation 为 forced：锁定为开，翻译失败不发原文 */
    CC_FEAT_RECEIVE_AUTO_TRANSLATE_DEFAULT = 5, /* msg.receive_auto_translate_default：没有会话设置时接收自动翻译默认开 */
    CC_FEAT_TRANSLATION_ZH = 6,              /* i18n.translation_zh：翻译语言含中文 */
    CC_FEAT_AUTO_TRANSLATE_SETTINGS = 7,     /* 设置里的“自动翻译”页：3、5、6 任一 */
    CC_FEAT__COUNT
};

typedef struct {
    int edition;               /* CC_EDITION_* */
    char name[8];              /* "normal" | "zh" | "es" */
    bool language_switch;      /* 提供界面语言切换（含跟随系统）；西语固定版没有 */
    bool language_fixed_es;    /* 界面语言恒为西语 */
    char default_language[8];  /* 未登录页、偏好未加载时的界面语言："es"（西语固定版）或 ""（跟随系统） */
    char fallback_language[8]; /* 跟随系统且系统语言不支持时："zh-Hans"（中文特供版）或 "es" */
    char package_suffix[32];   /* 包名尾缀："" / "-中文特供版" / "-西语固定版" */
} cc_edition_policy;

/* 版本名 → CC_EDITION_*（去首尾空白、不分大小写）；NULL、空串、未知返回 -1。 */
int cc_edition_from_name(const char *name);
/* 编译时的 RC_EDITION（静态字符串）。 */
const char *cc_build_edition(void);
/* 某版本的差异策略；未知取值按正常版。 */
void cc_edition_policy_for(int edition, cc_edition_policy *out);
/* 本核心实例的编译版本（任意线程可调）。 */
int cc_app_edition(cc_core *core);

/* 某功能当前是否可用（CC_FEAT_*；任意线程可调，不做 IO）。未登录、未拿到服务端权益、已到期、越界一律 false。 */
bool cc_feature_enabled(cc_core *core, int feature);
/* 已删除消息是否按原文显示（deleted_reason 0–6，见 chatly_model.h cc_deleted_reason）：管理员撤回一律否；
 * 撤回与缺原因看 VIEW_RECALLED，为对方删除两项任一，清空看 PEER_HISTORY_VIEW，其余与未知取值否。 */
bool cc_feature_retains_deleted(cc_core *core, int deleted_reason, bool recalled_by_admin);

typedef struct {
    bool known;                /* 本次登录已从服务端拿到权益且未到期 */
    uint32_t features;         /* 1u << CC_FEAT_* */
    int send_translation;      /* CC_SEND_TR_* */
    bool has_default_pair;     /* 发送翻译默认语言对（msg.send_translation.default_pair）；没有时界面按 zh → es */
    char pair_source[4], pair_target[4];
    int64_t next_change_at_ms; /* 服务端时间的最早到期（Unix 毫秒），0 没有 */
    char version[40];
    uint64_t generation;       /* 每变化一次加一 */
} cc_entitlements;
void cc_entitlements_get(cc_core *core, cc_entitlements *out);
/* 立即重新拉取（未登录时以 CC_EV_FAILED 结束）。成功事件 payload 同 CC_EV_ENTITLEMENTS_CHANGED。 */
cc_req cc_entitlements_refresh(cc_core *core);
/* ---- 扫码登录（T074）----
 * 流程：cc_qr_login_start → 核心创建扫码会话并推 WAITING（payload 里的 qr_content 就是要显示的二维码内容，
 * 用 cc_qr_matrix 编成模块矩阵绘制）→ 手机确认后核心自动用登录码兑换（带本机设备名与平台）→ DONE，会话已建立，
 * 与密码登录成功后相同（cc_session_get 可读；WebSocket 仍由界面 cc_ws_start）。状态靠每 2 秒轮询，另开一条匿名
 * WebSocket 订阅推送加速（与 cc_ws_qr_subscribe 的 CC_WS_QR 通道互不影响，状态不以 CC_EV_WS_* 报告）。
 * 二维码过期（服务端报过期、会话不存在、登录码已被取走或本地估算超时）时自动换新码，连续最多 3 次后停在 EXPIRED。
 * 兑换与密码登录、退出在核心后台线程串行执行：兑换轮到时若已经登录（例如期间用密码登录成功）就不兑换，转 CANCELLED
 * （reason "superseded"）。兑换成功优先于并发的取消：会话已建立时仍推 DONE。
 * 事件 CC_EV_QR_LOGIN：req 为状态机的代次（每次开始、取消、换码、到达终态都变；界面以最后一条事件为准；
 * 它与命令 req 是同一数值空间但不是命令，不得传给 cc_cancel，取消用 cc_qr_login_cancel），
 * code 为 CC_QRL_*，message 为失败原因（可为空），payload：
 *   {"phase":"waiting","reason":"created","gen":n,"renewal":n,"qr_content":"<qr_id>"|null,"expires_at":"…"|null,
 *    "expires_in_ms":n,"retryable":bool,"fail":N,"kind":"…","status":n,"code":n|null,"user":{…},"device_id":"…"}
 * fail/kind/status/code 同 CC_EV_FAILED（只在 FAILED 时非零）；user、device_id 只在 DONE 时出现（同登录成功事件）。
 * reason 取值见 desktop/core/src/qr_login.h。 */
enum { CC_EV_QR_LOGIN = 32 };
enum {
    CC_QRL_IDLE = 0,
    CC_QRL_CREATING = 1,   /* 正在创建二维码（含过期后自动换码） */
    CC_QRL_WAITING = 2,    /* 二维码已显示，等手机确认 */
    CC_QRL_SIGNING_IN = 3, /* 手机已确认，正在兑换登录 */
    CC_QRL_DONE = 4,       /* 已登录 */
    CC_QRL_CANCELLED = 5,  /* 用户取消、服务端报已取消，或已用其他方式登录 */
    CC_QRL_EXPIRED = 6,    /* 自动换码次数用完；界面提示后可再 cc_qr_login_start */
    CC_QRL_FAILED = 7,     /* 创建失败、连续轮询失败或兑换失败；retryable 时可 cc_qr_login_retry */
};

typedef struct {
    int phase;             /* CC_QRL_* */
    uint64_t gen;
    char qr_id[40];        /* WAITING 时为二维码内容，否则空串 */
    char expires_at[64];   /* WAITING 时为服务端给的过期时间原文 */
    int64_t expires_in_ms; /* WAITING 时距过期的剩余毫秒（本地估算），否则 0 */
    int renewal;           /* 本次开始以来自动换码的次数 */
    bool retryable;        /* FAILED 时可用同一个登录码重试兑换 */
    int fail;              /* 最近失败的 CC_FAIL_* */
    bool push_ready;       /* 推送连接已就绪（只是加速，不影响结果） */
} cc_qr_login_status;

/* 开始或重新开始（等待中的旧二维码尽力通知服务端取消）。已登录返回 CC_ERR_BUSY；没配 API 地址 CC_ERR_INVALID；
 * 内存不足或无法启动线程 CC_ERR_NOMEM。 */
int cc_qr_login_start(cc_core *core);
/* 取消（任何非终态；等待中的二维码尽力通知服务端取消，正在兑换的请求被打断）。离开扫码页时调用。 */
void cc_qr_login_cancel(cc_core *core);
/* 兑换因网络、超时、5xx 等失败（status.retryable）时用同一个登录码重试；否则 CC_ERR_INVALID。 */
int cc_qr_login_retry(cc_core *core);
void cc_qr_login_status_get(cc_core *core, cc_qr_login_status *out);

/* 把文本编成二维码（字节模式、纠错 M、自动掩码，与 Swift 版 CoreImage 一致），模块按行写入 modules（1 = 深色），
 * *size 为每边模块数（21–177），不含静区（绘制时四周留 4 个模块宽的白边）。cap 至少 size×size（177×177 一定够）；
 * 放不下返回 CC_ERR_TOO_BIG，参数无效 CC_ERR_INVALID。任意线程可调。 */
#define CC_QR_MATRIX_MAX (177 * 177)
int cc_qr_matrix(const char *text, uint8_t *modules, size_t cap, int *size);
/* ---- 更新检查与下载（T018）----
 * 规则同 desktop-flutter features/update 与服务端 GET /versions/latest（handlers/version.rs）：
 * - 渠道 = 编译版本 × 平台/架构，与 Flutter 版沿用同一套后台版本渠道：
 *     正常版 stable、西语固定版 es、中文特供版 special；macOS 再加 "-macos-arm64" / "-macos-intel"（按本程序的编译架构）。
 *   cc_config.edition 为 NULL 时按编译版本（cc_build_edition，CMake RC_EDITION）定渠道；
 *   cc_config.edition 不是 NULL、""、"normal"、"zh"、"es" 之一时不检查更新（cc_update_* 返回 0 / CC_ERR_INVALID）。
 * - 查询带 platform、channel、current_version、current_build（服务端据构建号累计判断强制更新：当前（不含）到最新（含）之间
 *   任一活动版本标了强制，结果就是强制）。
 * - 是否更新由本机判断（同 Flutter isNewerThan）：版本号按点分数字逐段比较（先去掉第一个 '+' 或 '-' 及之后的部分，
 *   缺的段按 0），大的为新；相同再比构建号，大的为新；任一方版本号解析不了按“不更新”。服务端的 has_update 只记在事件里。
 * - 强制更新（mandatory）总是自动下载；可选更新在 auto_download 开启时自动下载。
 * - 安装包下载到 <data_dir>/updates/<版本>+<构建号>/package.<扩展名>（过程中写 .part，可断点续传：服务端支持 Range 时续传，
 *   否则从头下）；完成后校验大小（发布记录给了才校验）与 SHA-256（必需，没有就不下载），不符删除。只下载与校验，不安装（T053）。
 * - 调度：cc_update_start 后，延迟 start_delay_ms 第一次检查，之后每 interval_ms 一次；失败按 retry_min_ms 起翻倍退避，
 *   不超过 retry_max_ms 与 interval_ms，成功后恢复正常间隔。手动检查同样改写下一次的时间。
 * 检查与下载在核心另开的更新线程里串行执行，不占用命令队列；下载中提交的检查排在下载之后。
 * 本节函数只在界面线程调用（cc_update_cancel 除外：任意线程可调）。没配 api_base_url 时不可用。 */
enum {
    CC_EV_UPDATE_CHECKED = 40,    /* 一次检查结束：req 为 cc_update_check 返回的 ID（自动检查为 0）；code 为 CC_UPDATE_RESULT_*；
                                   * message 为失败原因；payload：{"result":"none|optional|mandatory|failed","manual":bool,
                                   * "channel","current_version","current_build","server_has_update":bool|null,
                                   * "release":{"id","version","build_number","mandatory","file_size"|null,"sha256"|null,
                                   *            "release_notes"|null,"package_ext"}|null,
                                   * "fail":"<CC_FAIL_* 名称>"|null,"status":HTTP 状态,"next_check_ms":n（-1 没安排）} */
    CC_EV_UPDATE_PROGRESS = 41,   /* 下载进度（节流约 200 ms 一次，只增不减）：req 为 cc_update_download 的 ID（自动下载为 0）；
                                   * payload {"done":n,"total":n（不知道为 0）,"version","build_number"} */
    CC_EV_UPDATE_DOWNLOADED = 42, /* 下载与校验结束：req 同上；code 为 0 或 CC_ERR_*；message 为失败原因；payload：
                                   * {"ok":bool,"fail":"<CC_UPDATE_FAIL_* 名称>"|null,"path":"…"|null,"size":n,"sha256":"…",
                                   *  "version","build_number","mandatory":bool,"reused":bool（已下好的文件校验通过直接复用）}；
                                   * 没有已知新版本或排队中被取消时只有 {"ok":false,"fail":…} */
};
enum { CC_UPDATE_RESULT_NONE = 0, CC_UPDATE_RESULT_OPTIONAL = 1, CC_UPDATE_RESULT_MANDATORY = 2, CC_UPDATE_RESULT_FAILED = 3 };
enum {
    CC_UPDATE_IDLE = 0,        /* 还没有检查结果 */
    CC_UPDATE_UP_TO_DATE = 1,
    CC_UPDATE_AVAILABLE = 2,   /* 有新版本，未下载 */
    CC_UPDATE_DOWNLOADING = 3,
    CC_UPDATE_READY = 4,       /* 已下载并校验通过：cc_update_status.path */
    CC_UPDATE_FAILED = 5,      /* 下载或校验失败（fail 为原因）；版本信息仍在，可再 cc_update_download */
};
enum {
    CC_UPDATE_FAIL_NONE = 0,
    CC_UPDATE_FAIL_NETWORK = 1,           /* "network"：网络、超时、服务端 5xx，或重试用尽 */
    CC_UPDATE_FAIL_NO_PACKAGE = 2,        /* "no_package"：发布记录没有可用的下载地址 */
    CC_UPDATE_FAIL_MISSING_CHECKSUM = 3,  /* "missing_checksum"：发布记录没有合法 SHA-256，拒绝下载 */
    CC_UPDATE_FAIL_SIZE_MISMATCH = 4,     /* "size_mismatch"：大小与发布记录不符（已删除） */
    CC_UPDATE_FAIL_CHECKSUM_MISMATCH = 5, /* "checksum_mismatch"：SHA-256 不符（已删除） */
    CC_UPDATE_FAIL_STORAGE = 6,           /* "storage"：本机磁盘读写失败或没有数据目录 */
    CC_UPDATE_FAIL_CANCELLED = 7,         /* "cancelled"：cc_update_cancel（已下的部分保留，下次续传） */
    CC_UPDATE_FAIL_REJECTED = 8,          /* "rejected"：下载地址被拒绝或换新地址后仍失效 */
    CC_UPDATE_FAIL_NO_RELEASE = 9,        /* "no_release"：还没有可下载的新版本（先检查） */
};

typedef struct {
    int start_delay_ms; /* 0 = 8000；负数 = 不自动检查（只响应 cc_update_check） */
    int interval_ms;    /* 0 = 6 小时 */
    int retry_min_ms;   /* 0 = 60000 */
    int retry_max_ms;   /* 0 = 1 小时 */
    bool auto_download; /* 可选更新也自动下载；默认 true（同 Flutter） */
} cc_update_opts;

typedef struct {
    int phase;               /* CC_UPDATE_* */
    bool checking;           /* 正在检查 */
    bool scheduled;          /* 自动检查已开启 */
    int last_result;         /* 最近一次检查的 CC_UPDATE_RESULT_*；没检查过为 -1 */
    int fail;                /* 最近一次下载的 CC_UPDATE_FAIL_* */
    int check_failures;      /* 检查连续失败次数 */
    int64_t next_check_ms;   /* 距下一次自动检查的毫秒；没安排为 -1 */
    char channel[48];
    bool has_release;        /* 以下为已知的新版本 */
    char release_id[64];
    char version[64];
    int build_number;
    bool mandatory;
    uint64_t file_size;      /* 0 = 发布记录没给 */
    char sha256[65];         /* 小写十六进制；空串 = 没给（不能下载） */
    uint64_t done, total;    /* 下载进度 */
    char path[1024];         /* READY 时安装包路径 */
} cc_update_status;

void cc_update_opts_defaults(cc_update_opts *out);
/* 开启自动检查（opts 为 NULL 用默认值）；再次调用按新设置重新安排（下一次检查在 start_delay_ms 后）。 */
int cc_update_start(cc_core *core, const cc_update_opts *opts);
/* 停止自动检查（进行中的检查或下载照常结束；手动检查仍可用）。 */
void cc_update_stop(cc_core *core);
/* 改“自动下载可选更新”；打开时若已有未下载的新版本立即开始下载。 */
void cc_update_set_auto_download(cc_core *core, bool on);
/* 立即检查一次（结果为 CC_EV_UPDATE_CHECKED，req 为返回值）。不可用返回 0。
 * 核心收到需要升级（HTTP 426、业务码 42601、WS 握手 426）时自动标记并检查一次：本次运行里有新版本一律按强制
 * （结果 MANDATORY、自动下载、取消不记为拒绝），不论发布记录是否标了强制、是否打开自动下载（同 Flutter）。 */
cc_req cc_update_check(cc_core *core);
/* 下载已知的新版本（结果为 CC_EV_UPDATE_DOWNLOADED）；已就绪的重新校验后直接报告成功。不可用返回 0。 */
cc_req cc_update_download(cc_core *core);
/* 取消进行中的检查与下载、以及排队的下载（各自推送取消结果）。被取消的可选版本不再自动下载，直到再次 cc_update_download。
 * 返回 true 表示确实取消了什么。 */
bool cc_update_cancel(cc_core *core);
/* 读当前状态（任意线程可调）。 */
void cc_update_status_get(cc_core *core, cc_update_status *out);

/* ---- 会话列表同步（T080）----
 * 登录成功后核心自动：从本地缓存发布会话列表快照（source CACHE、flags STALE|LOADING）→ 拉 /settings/general、/chats、
 * /chats/archived、/chat-folders（有游标时增量 ?since=）→ 写回本地数据并重新发布（source SERVER）；实时连接每次就绪
 * （含重连）再拉一次，并按会话 join 房间（房间类事件只推给 join 过的连接）。列表类实时事件（新消息、已读、编辑删除、
 * 清空、建群改群解散退群、删好友、好友资料、通知重置、分组、标未读、删聊天、隐藏消息）由核心更新快照：能就地改的就地改
 * （去重：同一消息 ID 或比末条更旧的不改预览、不计未读），改不了的合并成一次重拉。
 * 快照：行按 置顶 → 末条消息时间倒序 → 服务端顺序 排列，未归档在前、已归档（CC_CHAT_ROW_ARCHIVED）在后；
 * flags：CC_VIEW_LOADING 正在同步，CC_VIEW_STALE 还没有被服务端确认（刚启动、实时连接断开后直到下一次整表同步成功）；
 * error：最近一次 /chats 失败的码（成功清零，缓存照常显示）；validated_at_ms：最近一次 /chats 成功的时间；
 * folders_json：{"supported":bool,"max_folders":n,"folders":[分组对象…]}（按 position、created_at、id 排好，含未完成编辑的乐观结果）。
 *
 * 操作（置顶、通知、归档、标未读、全部已读、分组编辑）：调用时立即在快照里乐观生效，请求在核心后台线程按提交顺序执行；
 * 成功推 CC_EV_DONE（payload {"op","id","superseded":bool,"result":<服务端响应>}），失败推 CC_EV_FAILED（payload 同
 * CC_FAIL_*，另有 "op" 与 "rolled_back":true）并撤销乐观结果（回到服务端状态，或同一属性更新的那次操作）；网络、超时、5xx
 * 等结果不确定的失败另排一次重拉。同一会话同一属性在执行前又被改了：旧的不发请求，以 superseded 完成。
 * 提交后退出或换了账号的操作不会替新账号发请求（以 CC_FAIL_CANCELLED 失败）。参数不合法返回 0。
 * 新建分组没有乐观结果（等服务端分配 ID）。分组对象字段与限制见服务端（名称 1–24 字，最多 max_folders 个：超出 50001）。 */
enum {
    CC_EV_CHATS_SYNCED = 48,  /* 一次同步结束：req 为 cc_chat_list_sync 的 ID（自动同步为 0）；code 为 0 或失败的码；payload
                               * {"ok":bool,"trigger":"auto|manual","synced":["chats","archived","settings","folders"…],
                               *  "failed":[…],"count":未归档行数,"archived":已归档行数,"error":码} */
    CC_EV_CHAT_SETTINGS = 49, /* 通用设置（GET /settings/general）变了：payload 为原文；req 0 */
};
enum { CC_NOTIFY_ALL = 0, CC_NOTIFY_MENTIONS = 1, CC_NOTIFY_MUTED = 2 }; /* notification_settings 三态 */

/* 立即同步一次全部（设置、会话、已归档、分组）。结果：CC_EV_CHATS_SYNCED，另有 DONE / FAILED。 */
cc_req cc_chat_list_sync(cc_core *core);
cc_req cc_chat_set_pinned(cc_core *core, const char *room_id, bool pinned);
/* mode 为 CC_NOTIFY_*；mute_seconds 只在 MUTED 时有效：0 = 一直静音，否则 60 s – 366 天（服务端校验） */
cc_req cc_chat_set_notify(cc_core *core, const char *room_id, int mode, int64_t mute_seconds);
/* 归档（DELETE /chats/{id}）/ 取消归档（POST /chats/{id}/restore） */
cc_req cc_chat_set_archived(cc_core *core, const char *room_id, bool archived);
/* 标为未读 / 取消标记（PUT/DELETE marked-unread）。把有未读消息的会话标为已读走已读上报（T083），不在这里 */
cc_req cc_chat_set_marked_unread(cc_core *core, const char *room_id, bool marked);
cc_req cc_chat_read_all(cc_core *core);
/* 分组：folder_json / patch_json 为 JSON 对象（字段同服务端：name、emoji、include_types、exclude_flags、
 * include_room_ids、exclude_room_ids、position）。 */
cc_req cc_chat_folder_create(cc_core *core, const char *folder_json);
cc_req cc_chat_folder_update(cc_core *core, const char *folder_id, const char *patch_json);
cc_req cc_chat_folder_delete(cc_core *core, const char *folder_id);
cc_req cc_chat_folders_reorder(cc_core *core, const char *const *folder_ids, size_t n);
/* 通用设置原文复制进 buf：返回字节数；还没有为 0（buf 为空串）；放不下 CC_ERR_TOO_BIG；未登录 0。 */
int cc_chat_general_settings(cc_core *core, char *buf, size_t cap);
/* ---- 时间线同步（T081）----
 * 每个打开的会话一个窗口：打开时先显示本地缓存（source = CACHE、STALE），再拉服务端最新一页并合并（source = SERVER）；
 * 向前翻页（before_id，先读本地缓存）、跳到某条（around_id）、向后翻页（since_id，跳转后用）；WS 每次就绪（含重连）后对打开的会话
 * 从补拉游标补齐（服务端带 room_seq 时走 /messages/sync，否则 since_id；超过页数上限只保留最新一页）。实时 message 推送并入
 * 贴着最新的窗口，message_update（edited）改正文。结果写入本地缓存，并以时间线快照发布（cc_timeline_acquire 读；
 * flags 的 CC_VIEW_LOADING / LOADING_OLDER / LOADING_NEWER 表示进行中，error 为最近一次失败的 CC_ERR_* 或服务端码）。
 * 条目 CC_TL_GAP_BEFORE：与前一条之间可能缺消息（补拉进行中或失败，失败后按 1/2/5/10 s 退避自动重试），补拉成功后清除；
 * 有缺口时快照带 CC_VIEW_STALE。
 * 命令都立即返回；结果事件 CC_EV_DONE payload：
 *   {"room_id":"…","generation":N,"added":n,"count":n,"has_more_before":b,"has_more_after":b,"mode":"latest"|"detached",
 *    "reset":b,"gap":b[,"in_window":true]}
 * 失败为 CC_EV_FAILED（payload 同 CC_FAIL_*），窗口保持原样；会话已关闭或被新的打开 / 跳转取代时以 CC_FAIL_CANCELLED 结束。
 * 未登录、room_id 为空、超过 256 字节或含 [A-Za-z0-9_-] 以外的字符时返回 0。最多同时打开 16 个会话，超出时自动关闭最久没用的
 * （“用过”含 cc_timeline_acquire / cc_timeline_generation）：它的快照随之撤下，并推 CC_EV_TIMELINE_RESET（CC_TL_RESET_CLOSED）。
 * 打开的会话即使不在会话列表里也会在实时连接上订阅（join），关闭后不再随重连订阅。 */
enum {
    CC_EV_TIMELINE_RESET = 56,    /* 窗口被整体换掉（界面丢弃滚动位置）：message 为 room_id，code 为 CC_TL_RESET_*，req 为 0 */
    CC_EV_TIMELINE_INCOMING = 57, /* 有新消息到达（含跳转窗口外的）：message 为 room_id，code 为条数，req 为 0 */
};
enum {
    CC_TL_RESET_RELOAD = 1, /* 补拉超页或积压过多：只保留最新一页 */
    CC_TL_RESET_JUMP = 2,   /* 跳转到不在窗口里的消息 */
    CC_TL_RESET_LATEST = 3, /* 从跳转窗口回到最新 */
    CC_TL_RESET_CLOSED = 4, /* 超过同时打开上限，最久没用的会话被自动关闭（快照已撤下；要看须重新 cc_timeline_open） */
};
/* 打开会话；已打开时：跳转窗口回到最新，贴着最新的窗口重新向服务端确认。之前排队的翻页与跳转作废。 */
cc_req cc_timeline_open(cc_core *core, const char *room_id);
/* 向前（更早）/ 向后（更新，跳转窗口用）翻一页；同方向已有还在排队的返回它的请求号（已开始执行的不合并：再提交一条接着翻）。
 * 没打开的会话返回 0。 */
cc_req cc_timeline_load_older(cc_core *core, const char *room_id);
cc_req cc_timeline_load_newer(cc_core *core, const char *room_id);
/* 跳到某条消息（快照 anchor_id 与条目 CC_TL_ANCHOR 标出它）：已在窗口里不发请求（payload "in_window":true）；
 * 否则按 around_id 拉取，与当前窗口不重叠时换成跳转窗口（has_more_after 为 true 时实时消息不并入，再 cc_timeline_open 回到最新）。
 * 消息不存在或不可见为 CC_EV_FAILED（not_found）。没打开的会话返回 0。 */
cc_req cc_timeline_jump(cc_core *core, const char *room_id, const char *message_id);

/* ---- 图片管线（T092）----
 * 头像与图片附件：换签名下载地址（内存缓存，到本地有效期或下载遇 401/403/410 时重新换一次）→ 下载到当前账号的磁盘缓存
 * → 在核心的图片线程上解码（解码器由平台层经 cc_image_set_decoder 提供：macOS ImageIO、Windows WIC，处理 EXIF 方向、
 * 按 max_px 缩小；动图只取第一帧）→ 结果进结果队列，推 CC_EV_IMAGE_READY 并唤醒；界面线程 cc_image_poll 取出后上传纹理。
 * 磁盘缓存在 <data_dir>/accounts/<账号>/media/，键是稳定标识（不含会过期的签名地址）：头像为 种类 + owner + 版本，
 * 附件为 room + object key；按最近使用淘汰（256 MiB、4000 个），头像 7 天后重新下载（下载失败时继续用旧文件，5 分钟内
 * 不再刷新）；缓存文件或整个目录被外部删掉时重建目录、重新下载。手动退出（cc_auth_logout，含账号数据没打开时）删除整个
 * 缓存目录，没删完（Windows 文件被占用）时留 media-clear.dat，该账号下次登录接着删；账号被另一个实例占用时只留标记、
 * 不删（与账号数据一致）；会话被动结束只取消进行中的请求、保留文件。同一缓存键同时只下载一份；同一缓存键 + max_px + flags 的
 * 请求合并成一个任务，结果的 reqs 列出全部请求号。没有登录或账号数据没打开（例如另一个实例占着账号）时请求以
 * CC_IMAGE_FAILED 结束。缩略图优先、原图按需由界面决定：列表请求 thumbnail_key（没有再用 key + max_px），查看器再请求原图。 */
enum { CC_EV_IMAGE_READY = 80 }; /* 有图片结果待取（cc_image_poll）：req 0，code 为当时待取的条数；取走前不重复推 */
enum {
    CC_IMAGE_USER_AVATAR = 1, /* owner = 用户 ID；version = avatar_object_key，没有时 "url:" + avatar_url（只作版本号，不请求它） */
    CC_IMAGE_ROOM_AVATAR = 2, /* owner = 房间 ID；version 同上 */
    CC_IMAGE_ATTACHMENT = 3,  /* owner = 房间 ID；version = 附件 object key（缩略图 thumbnail_key 或原图 key） */
    CC_IMAGE_STICKER = 4,     /* 贴纸面板（T034）：owner = pack_id；version = 贴纸的 image_object_key（cc_sticker_packs_get 给出）；
                               * 经 GET /emoji-packs/download-url 换签名，磁盘缓存 7 天（同头像；也是发贴纸时取原图的缓存） */
    CC_IMAGE_LINK_PREVIEW = 5, /* 链接预览封面（T035）：owner = 房间 ID（只作缓存分区标识）；version = 消息快照
                                * text 部件 extra.link_preview.image_key（cc_link_preview_resolve 的 image_url 是 1 小时签名地址，
                                * 不用它）；经 GET /link-previews/image?key=（302 + Location）换签名，不跟随跳转、不带用户令牌去对象存储；
                                * 磁盘缓存同附件不按时间刷新。服务端 404（老服务端无此接口或 key 无效）为 CC_IMAGE_NOT_FOUND */
};
enum { CC_IMAGE_FILE_ONLY = 1u << 0 }; /* 只下载到磁盘缓存、不解码（结果只有 path：原图另存、交给系统打开） */
enum {                                 /* 结果状态 */
    CC_IMAGE_OK = 0,
    CC_IMAGE_NOT_FOUND = 1,   /* 没有头像（success=false）、对象不存在或无权访问（404、403 业务拒绝）：显示占位，不必重试 */
    CC_IMAGE_UNSUPPORTED = 2, /* 格式不支持或系统缺解码器（Windows 没装 WebP / HEIF 扩展）：显示占位 */
    CC_IMAGE_CORRUPT = 3,     /* 解不出来（缓存文件随之删除） */
    CC_IMAGE_FAILED = 4,      /* 网络、服务端、磁盘、未登录等：可稍后重试 */
    CC_IMAGE_CANCELLED = 5,   /* cc_image_cancel、退出登录、会话结束或核心销毁 */
    CC_IMAGE_TOO_BIG = 6,     /* 文件超过 64 MiB 或解码结果超过平台上限 */
};
typedef struct {
    int kind;          /* CC_IMAGE_USER_AVATAR … */
    const char *owner; /* [A-Za-z0-9_-]，1–256 字节 */
    const char *version; /* 1–1024 字节，不含控制字符 */
    int max_px;        /* 解码后最长边上限（只缩小），0 = 原尺寸（受平台上限 8192） */
    uint32_t flags;    /* CC_IMAGE_FILE_ONLY */
} cc_image_ref;
/* 解码输出：RGBA8、直通 alpha、行宽 w*4；rgba 用 malloc 分配，所有权交给核心 */
typedef struct {
    int w, h;
    uint8_t *rgba;
} cc_image_pixels;
/* 解码回调（图片线程上调用，可能多个线程同时调用）：返回 CC_IMAGE_OK / UNSUPPORTED / CORRUPT / TOO_BIG / FAILED。 */
typedef int (*cc_image_decode_fn)(void *user, const char *path, int max_px, cc_image_pixels *out);
/* 设置解码器（界面线程，创建核心之后、第一次请求之前）。没有解码器时非 FILE_ONLY 的请求以 CC_IMAGE_UNSUPPORTED 结束。 */
void cc_image_set_decoder(cc_core *core, cc_image_decode_fn fn, void *user);

typedef struct {
    const char *key;     /* 请求的缓存键（cc_image_key） */
    const cc_req *reqs;  /* 合并在这个任务里的请求号 */
    size_t nreqs;
    int status;          /* CC_IMAGE_* */
    int32_t code;        /* 诊断：失败时的 CC_ERR_*、HTTP 状态或业务码，成功为 0 */
    int w, h;            /* 解码尺寸（FILE_ONLY 为 0） */
    const uint8_t *rgba; /* w*h*4 字节，FILE_ONLY 或失败为 NULL */
    const char *path;    /* 磁盘缓存文件（成功时），之后可能被淘汰或随退出删除，需要长期保存的要自己复制 */
} cc_image_result;

/* 提交请求，立即返回请求号；ref 不合法返回 0。 */
cc_req cc_image_request(cc_core *core, const cc_image_ref *ref);
/* 取消（不阻塞）：该请求以 CC_IMAGE_CANCELLED 出现在结果里；任务里没有别的请求时停止下载。找到返回 true。 */
bool cc_image_cancel(cc_core *core, cc_req req);
/* 取出全部结果（界面线程）；*out 指向的数组与其中的像素在下一次 cc_image_poll 或 cc_core_destroy 前有效。 */
size_t cc_image_poll(cc_core *core, const cc_image_result **out);
/* 缓存键："<kind>:<owner>:<version>@<max_px>"，FILE_ONLY 再加 "#f"。ref 不合法或放不下返回 CC_ERR_INVALID。 */
int cc_image_key(const cc_image_ref *ref, char *out, size_t cap);
/* ---- 已读与未读（T083，规则同 015 已读水位 FR-021 视口已读；节流与失败处理对照 desktop-macos ReadReportPolicy）----
 * 上报：界面在“可读条件”每次变化时（窗口激活/失焦、会话区显示/被遮挡、滚动、进出定位窗口、时间线代号变化）调用
 * cc_read_update。窗口激活（应用在前台）与会话区可见两项同时成立才算可读；不要求停在底部（015 FR-021：按视口内最新的
 * 他人消息逐步上报，离开底部也推进，替代旧的“距底 ≤120 点”口径）。目标取 visible_latest_id 及之前最新的一条他人、
 * 已确认、未删除的消息（系统消息也算）。visible_latest_id 原则上必须给；只有界面声明视口已含窗口最新一条（at_latest
 * 为 true，且不在定位窗口）时才可为 NULL（取窗口最新一条）；其余情况给 NULL 这次不上报——避免视口停在中间时把整窗
 * 标成已读。定位窗口（viewing_context 为 true，或时间线快照 has_more_after 为 true）必须给出视口内最新 ID
 * （015 US5：从第一条未读的定位窗口往下看同样逐步推进）。节流：两次发出至少间隔 300 ms，期间的变化合并为最新目标，
 * 之后 POST read_until。同一时刻只有一个“当前会话”：换会话或传 room_id NULL 离开时，旧会话还没发出的上报与失败
 * 重试丢弃，已在执行的旧请求立即取消（不占住核心后台线程、不挡新会话的上报）。水位只前进；网络、超时、5xx、429/408、TLS 等网络层失败按
 * 1/2/5/10 s 退避重试，实时连接重新就绪时立即重试，已被本人其他设备的回执覆盖的不再重试；403/404 等不重试。
 * relay_only 运行模式不上报。成功后会话列表就地清掉“标为未读”，目标不早于末条时未读清零；其余以服务端推回的本人
 * message_read 为准（带 unread_count 时直接覆盖未读，015 FR-024）。
 * 一次进入会话后的第一次上报：会话列表显示没有未读、没被标未读、服务端水位就是目标或晚于目标时不发请求；被标未读时
 * 照常上报（服务端会清除标记）。停留期间手动“标为未读”不会被自动上报清掉，直到有更新的消息被看到。
 * 对方水位：他人 message_read 按 (会话, 读者) 记录（read_until_at，缺省时取时间线快照里该消息的时间），只前进，
 * 前进时推 CC_EV_READ_PEER；退出或换账号清空。界面显示双勾：消息 status 为 "read"，或 sort_us 不晚于对方水位。 */
enum {
    CC_EV_READ_REPORTED = 72, /* 一次上报结束（req 0）：message 为 room_id；code 为 0 或失败码；payload
                               * {"room_id","message_id","ok":bool,"count":n（成功时，本次新读条数）,"fail":CC_FAIL_*,
                               *  "kind":"…","retry_ms":n（会重试时的等待，不重试为 -1）,"stale":bool（已换会话，只更新列表）} */
    CC_EV_READ_PEER = 73,     /* 对方水位前进（req 0）：message 为 room_id；payload
                               * {"room_id","reader_id","message_id","read_until_us":n} */
};
typedef struct {
    bool window_active;            /* 承载会话的窗口是激活窗口且应用在前台 */
    bool visible;                  /* 会话区在屏幕上（未最小化、未被弹窗或抽屉盖住） */
    bool viewing_context;          /* 正在看跳转（around_id）取回的定位窗口：此时必须给 visible_latest_id */
    const char *visible_latest_id; /* 视口内最新一条消息 ID；快照里找不到时这次不上报。NULL 只在 at_latest 为 true
                                    * 且不在定位窗口时有效（取窗口最新一条），否则这次不上报 */
    bool at_latest;                /* 视口已含时间线窗口最新一条（滚到底）；只决定 visible_latest_id 能否为 NULL */
} cc_read_cond;
/* room_id 为 NULL 或空串表示离开会话（不在任何会话页）。cond 为 NULL 视为不可读。
 * 返回 0；room_id 不合法 CC_ERR_INVALID；未登录 CC_ERR_CLOSED。不阻塞（只读快照、登记目标）。 */
int cc_read_update(cc_core *core, const char *room_id, const cc_read_cond *cond);
/* 对方水位（created_at 微秒，与时间线条目 sort_us 同口径）：reader_id 为 NULL 取该会话所有他人里最大的；没有为 0。任意线程。 */
int64_t cc_read_peer_until_us(cc_core *core, const char *room_id, const char *reader_id);
/* 水位不早于 sort_us 的他人个数（群聊“N 人已读”，只统计本次登录收到的推送）。任意线程。 */
int cc_read_peer_count(cc_core *core, const char *room_id, int64_t sort_us);
/* 已读详情（GET …/messages/{id}/reads?meta=1）。成功 CC_EV_DONE payload：
 * {"room_id","message_id","readers":[{"user_id","username","nickname","avatar_url","read_at","read_at_ms",
 *  "read_at_approximate":bool}…],"count":n,"restricted":bool,
 *  "restricted_reason":"not_sender|group_too_large|message_too_old|…"|null,"member_limit":n|null,"expire_seconds":n|null}
 * （旧服务端回数组时 restricted 为 false、两个上限为 null）；失败 CC_EV_FAILED（payload 同 CC_FAIL_*）。
 * restricted 时界面显示“不可查看”；read_at_approximate 时不显示精确时间。参数不合法或未登录返回 0。 */
cc_req cc_read_details(cc_core *core, const char *room_id, const char *message_id);
/* 会话列表“标为已读”（同 Swift ChatListController.markChatRead）：有未读且有末条时上报读到末条（乐观清零未读与标记，
 * 失败回滚，结果不确定时重拉列表）；末条是本机还没确认的待发消息（本地 ID）时改用时间线里最新一条已确认的消息，
 * 时间线没打开或没有时不上报；不上报时取消“标为未读”（同 cc_chat_set_marked_unread(false)）。
 * 结果事件同会话列表操作（op 为 "read" 或 "marked_unread"）。会话不在列表、参数不合法或未登录返回 0。 */
cc_req cc_chat_mark_read(cc_core *core, const char *room_id);
/* ---- 发送管线（T082）----
 * 文字 / 图文（附件须已上传：上传本身见 T032）、引用、链接预览令牌、转发。每条消息先以本地待发行出现在时间线快照里
 * （条目 local_id 为 "local-" + UUID、delivery 为 CC_DELIVERY_SENDING），服务端回执到达后换成服务端行（local_id 保留，
 * 界面可据此保持同一行）；回执与实时广播先后任意都只留一条。
 * 三态：
 *   - SENDING：请求进行中；
 *   - FAILED：确定没发出去（服务端明确拒绝：4xx、未登录；或发出前就被取消）；
 *   - UNCERTAIN：不知道服务端收没收到（超时、连接失败 / 中断、发出后取消、408/500/502/503/504、2xx 回执解析不了或
 *     room_id 对不上）。一条一旦进过 UNCERTAIN 就一直是 UNCERTAIN：之后的重发即使被明确拒绝或在发出前取消，也只回到
 *     UNCERTAIN（前一次可能已落库），直到收到回执或被丢弃。
 * UUID 同时是 idempotency_key：同一条的自动重试、手动重发、重启后重发都带同一个键，服务端只落一条。
 * 只有已知服务端支持幂等（消息运行模式 persist）时才自动重试（最多 3 次，间隔 0.5 s、1 s；只重试超时 / 连接类与
 * 408/429/502/503/504，500 不重试；401 只在令牌被拒并已刷新时再试一次），实时连接每次就绪（含重连）时把 24 小时内、首发时
 * 就是 persist 的 UNCERTAIN 再自动重发一次（同键重放即回执；就绪时还不知道运行模式的，模式拉到后补一次）；
 * relay_only 或还不知道运行模式时服务端不认幂等键，超时等一律停在 UNCERTAIN，绝不自动重提，由用户决定重发（可能重复）或丢弃。
 * 不按内容匹配实时广播：本人其他设备发出同样内容的消息不会把本地 UNCERTAIN 当作已发出。
 * 网络请求在发送线程上进行（按需启动，最多 16 个），不阻塞时间线、已读等其他命令：同一会话内按提交顺序发送，不同会话
 * 互不阻塞（16 个会话都在发时新会话排队），用户新发的消息优先于就绪时的自动重发；cc_cancel 可取消排队或进行中的发送（cc_cancel 返回 true 时这次发送一定被取消）。
 * 待发行落本地数据（relay_only / 加密会话除外），重启登录后恢复；上次停在 SENDING 的恢复为 UNCERTAIN。
 * 退出登录、会话结束、换账号时立刻取消进行中的请求，结果丢弃（不写进新账号）；手动退出连同待发行一起清除，被动结束保留到该账号
 * 下次登录。发出前就发现会话已不在时不算失败，保持原状态（新消息为 UNCERTAIN）。
 * 未登录、room_id 不合法（为空、超过 256 字节、含 [A-Za-z0-9_-] 以外的字符）或内容不合法时返回 0。
 * 结果：CC_EV_DONE payload {"room_id","local_id","state":"sent"|"discarded","message_id","message"?:服务端消息}；
 * 失败为 CC_EV_FAILED（payload 同 CC_FAIL_*），待发行此时已是 FAILED 或 UNCERTAIN（看 CC_EV_SEND_STATE 或快照）。 */
enum {
    CC_EV_SEND_STATE = 64, /* 待发行状态变了：code 为 CC_DELIVERY_* 或 CC_SEND_DISCARDED，message 为 local_id，req 为 0；payload
                            * {"room_id","local_id","state":"sending|sent|failed|uncertain|discarded","message_id":服务端 ID 或 null}；
                            * failed / uncertain 时另带最近一次失败原因 "fail":CC_FAIL_*、"status":HTTP 状态、"error":失败原因文字（可为空串） */
};
enum { CC_SEND_DISCARDED = 4 }; /* CC_EV_SEND_STATE 的 code：已丢弃 */
#define CC_SEND_LOCAL_ID_LEN 48  /* 本地 ID 缓冲大小（"local-" + 36 + 结尾 0，留余量） */
typedef struct {
    const char *text;               /* 正文（去首尾空白；可为 NULL 或空，此时至少要有一个附件） */
    const char *link_preview_token; /* POST /link-previews/resolve 的 preview_token，挂在正文部件上；可为 NULL（需有正文） */
    const char *quoted_message_id;  /* 引用的消息 ID，可为 NULL */
    /* 已上传附件的 JSON 数组，可为 NULL：[{"type":"image|video|audio|file","key":"…","name"?,"mime"?,"size"?,"width"?,"height"?,
     * "duration_ms"?,"thumbnail_key"?,"extra"?（仅图片：贴纸）}]，其余字段丢弃；最多 32 个。部件顺序：正文在前，附件按数组顺序。 */
    const char *attachments_json;
    /* 发送前翻译的原文（正文 text 是译文）：去首尾空白后为空视为没带，超过 CC_SEND_ORIGINAL_MAX 个字符或不是合法 UTF-8 时不受理（返回 0）。
     * 随请求体的 original_text 提交；服务端只回给发送人自己，WS 帧不带（核心合并时保留本地已有的）。可为 NULL */
    const char *original_text;
} cc_send_in;
#define CC_SEND_ORIGINAL_MAX 10000 /* original_text 的字符数上限（服务端同） */
/* 发消息。local_id 非 NULL 时写入本地 ID（cap 至少 CC_SEND_LOCAL_ID_LEN）。 */
cc_req cc_send_message(cc_core *core, const char *room_id, const cc_send_in *in, char *local_id, size_t cap);
/* 转发一条消息到 room_id。from_room_id 为原消息所在会话（可为 NULL：本地待发行就不显示原消息内容）。 */
cc_req cc_send_forward(cc_core *core, const char *room_id, const char *message_id, const char *from_room_id, char *local_id,
                       size_t cap);
/* 重发 FAILED / UNCERTAIN 的待发行（同一个幂等键）；正由就绪时自动重发的也可以（取消自动重发，按这次发送；自动重发
 * 已成功、结果还没落地时直接采用它，以 DONE state "sent" 结束）；用户发起、还在发送中的以 CC_ERR_BUSY 失败，没有这条为
 * not_found。 */
cc_req cc_send_retry(cc_core *core, const char *room_id, const char *local_id);
/* 丢弃 FAILED / UNCERTAIN 的待发行（本地删除，不通知服务端）；规则同上。自动重发已成功未落地时不删，以 DONE state "sent"
 * 结束；自动重发在途、取消前服务端已收下时，丢弃照常完成，结果到达后保留服务端行并再推一次 CC_EV_SEND_STATE "sent"。 */
cc_req cc_send_discard(cc_core *core, const char *room_id, const char *local_id);

/* ---- 附件上传与下载（T032）----
 * 发附件：本机文件 → 上传 → 交给发送管线发消息（同一 local_id、同一请求号；结果事件同 cc_send_message）。
 *   - 每个文件按扩展名定 mime 与类型（image / video / audio / file；不认识的扩展名为 file、不带 mime）。语音只有“单独一个、
 *     没有正文”时按 audio 发，否则按 file 发且不带 mime（服务端规定语音不能与其他部件混发）。
 *   - 图片（gif、svg 除外）在 original 为 false 时按 iOS 规则压缩：长边 1600、JPEG 质量 0.82，有透明的出 PNG，HEIC 转 JPEG，
 *     动图不动，没缩放且新文件不比原图小时保留原图；名字跟着改成 .jpg / .png。图片带宽高。视频缩略图与语音 / 视频时长见 cc_media_set_probe（T095）。
 *   - 先按 GET /system/upload-policy 预检（数量、单个大小、总大小；每次登录取一次，取不到不预检，交给服务端）。
 *   - 不超过 8 MiB 的文件签名后直传（签名过期重签一次），更大的走分片（服务端给片大小，并发 3，失败按片重试）；
 *     之后都要提交（attachments/commit），全部完成后发消息。服务端已有同内容的对象时直接用（秒传）。
 *   - 上传期间时间线有一条待发行（local_id、delivery SENDING；附件 key 为空串、local_path 为本机路径），会话列表行的
 *     last_delivery / pending 一并按它显示；进度见 CC_EV_UPLOAD_PROGRESS（约每 100 ms 一次）。
 *   - 失败：待发行变 FAILED（CC_EV_SEND_STATE，payload 另带 "upload":true），结果为 CC_EV_FAILED，payload 同 CC_FAIL_*，
 *     另带 "stage"（policy / prepare / sign / put / initiate / part / commit 等）；本地规则拒绝的带
 *     "reason"（too_many_attachments / file_too_large / total_too_large / unreadable / empty_file）、"limit"（个数或 MB）、
 *     "file_index"（-1 表示整体）。cc_send_retry 重发：已提交的文件不再传，分片会话还在且计划一致时只传缺的片；
 *     cc_send_discard 丢弃（同时中止服务端分片会话）。
 *   - cc_cancel 取消：停止上传、中止服务端分片会话，待发行变 FAILED（kind cancelled），可重发或丢弃。
 *   - 退出登录、会话结束、换账号：进行中与失败的上传待发行一律作废（不发消息、不推结果；只在内存，重启后也没有）。
 *   - 上传完成交给发送管线之后，取消、重发、丢弃都按发送管线的规则。
 * paths 为 1～CC_ATTACH_MAX 个可读的普通文件（UTF-8 路径）；正文规则同 cc_send_in.text。未登录、room_id 不合法、
 * 文件不存在或不是普通文件时返回 0。 */
#define CC_ATTACH_MAX 32
enum {
    CC_EV_UPLOAD_PROGRESS = 113,   /* req 为 cc_send_files 的请求号；payload {"room_id","local_id","done","total"}（字节，跨全部文件） */
    CC_EV_DOWNLOAD_PROGRESS = 114, /* req 为下载请求号；payload {"room_id","key","done","total"}（total 不知道为 0） */
};
typedef struct {
    const char *text;              /* 可为 NULL */
    const char *quoted_message_id; /* 可为 NULL */
    const char *const *paths;
    size_t count;
    bool original;                 /* true：图片发原图，不压缩 */
    const char *original_text;     /* 说明文字的译前原文（规则同 cc_send_in.original_text；需要有正文）；可为 NULL */
} cc_send_files_in;
cc_req cc_send_files(cc_core *core, const char *room_id, const cc_send_files_in *in, char *local_id, size_t cap);
/* 语音与视频元数据（022 T095）：平台层提供（macOS AVFoundation、Windows Media Foundation），在上传线程上调用（可能多个
 * 线程同时调用）。设置后 cc_send_files 对 audio / video 附件在准备阶段取时长（发消息带 duration_ms）与视频宽高，视频另在
 * 主文件之前生成并上传首帧缩略图（同图片缩略图：运行模式允许时、purpose thumbnail，发消息带 thumbnail_key；生成不了就不带）。
 * probe 返回 0 成功；thumb 把首帧 JPEG 写到 dst（≤ 1 MiB）并写 *size，返回 0 成功。界面线程，创建核心之后、第一次发送之前。
 * 没设置时与之前一样不带时长与视频缩略图。 */
typedef struct cc_media_info {
    int64_t duration_ms; /* -1 不知道 */
    int32_t width, height;
} cc_media_info;
typedef int (*cc_media_probe_fn)(void *user, const char *path, cc_media_info *out);
typedef int (*cc_media_thumb_fn)(void *user, const char *path, const char *dst, uint64_t *size);
void cc_media_set_probe(cc_core *core, cc_media_probe_fn probe, cc_media_thumb_fn thumb, void *user);
/* 消息运行模式下能否发（界面线程可调，不请求；FR-027，同 iOS / 服务端规则）。返回 CC_SEND_OK 或原因：
 *   - CC_SEND_DENY_E2EE：content_audit_mode = e2ee。服务端只收加密消息（明文接口 409），桌面端没有实现端到端加密，
 *     不降级明文。
 *   - CC_SEND_DENY_MODE_UNKNOWN：还没取到运行模式（不知道要不要加密），文字与附件一样不发。
 * 两种情况下所有发送入口都返回 0、不发请求：cc_send_message（文字、引用回复、贴纸）、cc_send_forward、cc_send_retry、
 * cc_send_files、cc_msg_edit（编辑另见 cc_msg_edit_check 的 CC_EDIT_DENY_MODE_UNKNOWN）。with_files 现在不影响结果，保留参数。
 * 模式未知只出现在**本账号第一次登录**、/settings/general 还没取到时（之后登录先用上次缓存的设置，立即已知）：核心取到
 * 设置后推 CC_EV_CHAT_SETTINGS，此后 cc_send_check 返回 CC_SEND_OK，自动放行，界面不用重试别的接口。界面做法：输入框照常
 * 可编辑；发送按钮按 cc_send_check 置灰并显示原因（MODE_UNKNOWN 显示“正在获取消息设置…”，E2EE 显示“桌面端暂不支持加密
 * 会话”）；收到 CC_EV_CHAT_SETTINGS 时重新调 cc_send_check 刷新按钮。不要自己排队待发：核心不替界面保留被拒的文字。
 * 取设置失败（会话列表同步 FAILED，例如离线）时一直是模式未知：提示里给“重试”，调 cc_chat_list_sync。
 * relay_only（仅中转）+ 明文：文字与附件都能发，附件不传缩略图（服务端拒绝），待发行不落本地数据。
 * 上传在后台开始前（含 cc_send_retry 重传）再按同样规则核对一次：期间变成不允许时待发行 FAILED，结果 CC_EV_FAILED 带
 * "stage":"prepare"、"reason":"e2ee_unsupported"|"runtime_unknown"，一个文件也不传。
 * 消息发送同样再核对：新发 / 重发在后台执行前不允许时以 CC_EV_FAILED（kind unknown）结束——新发不建待发行，重发的待发行
 * 保持原状态；发送线程每次尝试（含自动重试）前不允许时停止，一次都没发出的为 FAILED，发出过的按上一次结果。 */
enum {
    CC_SEND_OK = 0,
    CC_SEND_DENY_NO_SESSION = 1,   /* 未登录或 room_id 不合法 */
    CC_SEND_DENY_E2EE = 2,         /* 端到端加密运行模式（桌面端暂不支持） */
    CC_SEND_DENY_MODE_UNKNOWN = 3, /* 运行模式还不知道（文字与附件都不发；取到设置后自动放行） */
};
int cc_send_check(cc_core *core, const char *room_id, bool with_files);

/* 下载附件到文件：GET /rooms/{room}/messages/attachments/download 换预签名地址（10 分钟有效）后下载，过期（401/403/410）
 * 重新换地址（最多 2 次）。dest_path 为 NULL 时放进下载目录（偏好 download_dir，空为系统下载目录）：文件名取 name（没有取
 * key 的最后一段），去掉路径与非法字符；已有同名文件（或别的下载正占着）时依次试 "名 (1).扩展名"…。dest_path 非 NULL
 * 时原样使用（另存为，覆盖已有文件）。过程中写 <路径>.part，完成后改名；size 非 0 时校验大小。
 * 进度见 CC_EV_DOWNLOAD_PROGRESS。成功 CC_EV_DONE payload {"room_id","key","path"}（path 为最终路径，“在文件夹中显示”用）。
 * 失败 CC_EV_FAILED（payload 同 CC_FAIL_*，另带 "stage"）：.part 留着，同一会话同一 key 再下（下载目录或同一另存为路径）
 * 时接着下（带 If-Range，内容变了从头下）；最多记 16 个，换账号、退出时连同 .part 删掉。cc_cancel 取消：删 .part。
 * 未登录、参数不合法返回 0。 */
typedef struct {
    const char *room_id;
    const char *key;       /* 附件 key（cc_attachment.key） */
    const char *name;      /* 显示名，可为 NULL */
    uint64_t size;         /* 0 = 不知道 */
    const char *dest_path; /* NULL = 下载目录 */
} cc_download_in;
cc_req cc_attachment_download(cc_core *core, const cc_download_in *in);

/* ---- 兑换码与我的订阅（023 T006）----
 * 兑换：POST /api/redeem-codes/redeem {"code"}（合同见 specs/023-redeem-codes/plan.md）。提交前按服务端口径规范化：
 * 去掉全部空白（含全角空格等 Unicode 空白）与连字符（"-" 及 U+2010–U+2015、U+2212、全角 "－"），全角字母数字转半角，转大写；
 * 规范化后须为 4–32 位 [A-Z0-9]（生成码 16 位，自定义码 4–32 位），否则不发请求、直接以 CC_REDEEM_INVALID_FORMAT 结束。
 * 结果只推一条 CC_EV_REDEEM_RESULT（req 为 cc_redeem_code 的返回值；排队中被 cc_cancel 也是这一条，reason cancelled）：
 *   code 为 CC_REDEEM_*（0 成功），message 为服务端或本地原因（可为空串）；payload
 *   成功：{"ok":true,"reason":"ok","reward_type":"subscription_plan","plan":{"code","name"}|null,
 *          "duration_days":n|null（null = 长期码）,"expires_at":"RFC 3339"|null,"expires_at_ms":n|null,
 *          "permanent":bool（兑换后是否长期）,"extended":bool（在已有开通上顺延）}
 *   失败：{"ok":false,"reason":"<名称>","fail":CC_FAIL_*,"kind":"…","status":HTTP 状态或 0,"code":业务码或 null,
 *          "starts_at":"…"|null,"starts_at_ms":n|null（40930 时取错误体顶层或 details / data 里的 starts_at）,
 *          "retry_after_s":n|null（限流时的 Retry-After 秒数）}
 * 服务端返回 2xx（含响应看不懂的 decoding）即视为已兑换，核心随即重拉权益（同 GET /users/me/entitlements 的拉取路径），
 * “我的订阅”随之更新并推 CC_EV_SUBSCRIPTIONS_CHANGED。401 令牌被拒且已刷新时同一会话里自动再发一次（未到业务层，不会重复兑换）；
 * 其他失败不自动重试（限流按 retry_after_s 由界面提示）。
 * 会话绑定：提交时记下会话代次，执行前或请求期间退出、会话结束、换账号的，结果丢弃（reason cancelled），
 * 不重拉、不改新账号的权益与订阅。未登录、core 或 code 为 NULL、内存不足时返回 0。 */
enum {
    CC_EV_REDEEM_RESULT = 88,        /* 兑换结束（见上） */
    CC_EV_SUBSCRIPTIONS_CHANGED = 89, /* 我的订阅变了（req 0）：code 为当前条数，payload {"known":bool,"count":n,"generation":n}；
                                       * 内容用 cc_subscriptions_get 读 */
};
enum {
    CC_REDEEM_OK = 0,
    CC_REDEEM_NOT_FOUND = 1,         /* "not_found"：40430 兑换码不存在 */
    CC_REDEEM_NOT_STARTED = 2,       /* "not_started"：40930 未到开始时间（带 starts_at） */
    CC_REDEEM_ALREADY_REDEEMED = 3,  /* "already_redeemed"：40931 本账号已兑换过该码 */
    CC_REDEEM_ALREADY_PERMANENT = 4, /* "already_permanent"：40932 已长期拥有该套餐 */
    CC_REDEEM_PLAN_UNAVAILABLE = 5,  /* "plan_unavailable"：40933 套餐不可用 */
    CC_REDEEM_EXPIRED = 6,           /* "expired"：41031 已过有效期 */
    CC_REDEEM_EXHAUSTED = 7,         /* "exhausted"：41032 次数已用完 */
    CC_REDEEM_VOIDED = 8,            /* "voided"：41033 已作废 */
    CC_REDEEM_RATE_LIMITED = 9,      /* "rate_limited"：42901，或没有业务码的 429（带 retry_after_s） */
    CC_REDEEM_INVALID_FORMAT = 10,   /* "invalid_format"：42201、没有业务码的 422，或本地规范化后不合法（不发请求） */
    CC_REDEEM_UNAVAILABLE = 11,      /* "unavailable"：没有业务码的 404 / 405（服务端还没有兑换接口） */
    CC_REDEEM_NETWORK = 12,          /* "network"：DNS、连接失败、连接中断、TLS（请求已发出时结果不确定，核心会重拉权益） */
    CC_REDEEM_TIMEOUT = 13,          /* "timeout"：超时（结果不确定：服务端可能已兑换，核心会重拉权益，界面可提示查看我的订阅） */
    CC_REDEEM_SERVER = 14,           /* "server"：5xx */
    CC_REDEEM_UNAUTHORIZED = 15,     /* "unauthorized"：401 或已不在登录状态 */
    CC_REDEEM_CANCELLED = 16,        /* "cancelled"：cc_cancel、核心退出，或会话已变化。请求在途时被取消，服务端可能已兑换：
                                      * 会话未变时核心照样重拉权益，界面不应提示“未生效” */
    CC_REDEEM_UPGRADE_REQUIRED = 17, /* "upgrade_required"：426 / 42601，界面进入强制更新 */
    CC_REDEEM_DECODING = 18,         /* "decoding"：2xx 但响应看不懂（已兑换，权益照常重拉） */
    CC_REDEEM_UNKNOWN = 19,          /* "unknown"：其他（403、未知业务码等） */
};
#define CC_REDEEM_CODE_MIN 4
#define CC_REDEEM_CODE_MAX 32
/* 规范化（规则见上）。合法时写入 out（cap 至少 CC_REDEEM_CODE_MAX + 1）并返回长度；不合法返回 CC_ERR_INVALID
 * （out 仍写入去掉空白与连字符、转大写后的前缀，供界面回显）。 */
int cc_redeem_normalize(const char *in, char *out, size_t cap);
/* 规范化后按 4 位分组显示（"ABCD-EFGH-JKMN-PQRS"）；不合法时按已规范化的前缀分组。返回写入长度。cap 至少 40。 */
size_t cc_redeem_display(const char *in, char *out, size_t cap);
cc_req cc_redeem_code(cc_core *core, const char *code);

/* 我的订阅：当前权益里的有效套餐（GET /users/me/entitlements 的 plans，服务端顺序，按开通时间）。
 * 规则同权益：未登录、未拿到服务端权益、权益已到期为空且 known 为 false；本机判定已到期的单项不列出。 */
#define CC_SUBSCRIPTIONS_MAX 16
typedef struct {
    char code[64];          /* 套餐编码 */
    char name[256];         /* 套餐名称（服务端按界面语言给出；超长按 UTF-8 截断） */
    bool permanent;         /* 长期（expires_at 为 null） */
    int64_t starts_at_ms;   /* 开通时间（Unix 毫秒），没有或不合法为 0 */
    int64_t expires_at_ms;  /* 到期时间（服务端时间，Unix 毫秒）；长期为 0 */
} cc_subscription;
typedef struct {
    bool known;             /* 本次登录已从服务端拿到权益且未到期 */
    int count;              /* items 里的条数 */
    int total;              /* 服务端列出的合法条数（超过 CC_SUBSCRIPTIONS_MAX 时多出的不在 items 里） */
    uint64_t generation;    /* 列表每变化一次加一 */
    cc_subscription items[CC_SUBSCRIPTIONS_MAX];
} cc_subscriptions;
/* 任意线程可调，不做 IO。 */
void cc_subscriptions_get(cc_core *core, cc_subscriptions *out);

/* ---- 撤回、删除与对账（T084，019 FR-001～FR-004、FR-010～FR-012；规则见 desktop/core/src/msg_delete.h）----
 * 结果都写入本地缓存与时间线快照（界面照常按代号重取快照），不需要界面自己改消息：
 *   - 撤回后的行 is_deleted = true、deleted_reason 1（本人撤回）/ 2（管理员撤回），已取消置顶；开通 msg.view_recalled 时
 *     保留原文（本人与对方都可见），否则正文、分段、附件已去掉；引用了它的行引用块变成已删除占位。
 *     未保留原文的占位只在本次窗口里显示，之后的对账按服务端结果去掉（服务端对未开通者不再返回）。
 *   - 仅自己删除、他端仅自己删除（messages_hidden）：行直接从时间线与缓存消失。
 *   - 对方清空 / 对方删除聊天并同时为你删除：权益保留时之前的行标为 deleted_reason 3 / 4（带原文，只可复制、翻译、
 *     仅自己删除；权益收窄时由 T017 擦除），否则之前的行删除；删除聊天（本机或他端）同样按删除时间截断。
 *   - 离线对账：重连后会话列表整表同步拿到的 history_cleared_at / chat_deleted_at 截断本地消息；打开着的会话重新拉取
 *     服务端最近几页，删掉本地多出的行、换掉内容不同的行（撤回、他端隐藏、为对方删除、编辑）。
 * 命令只接受服务端消息 ID（不以 "local-" 开头；本机待发 / 失败的行用 cc_send_discard），1～CC_MSG_DELETE_MAX 条，
 * 重复的去掉，按 100 条一批提交；参数不合法、未登录返回 0。成功 CC_EV_DONE，失败 CC_EV_FAILED（payload 同 CC_FAIL_*，
 * 已成功的批次照样落地，并在失败 payload 里列出：撤回 "recalled_ids"、隐藏 "hidden_ids"）。
 * 常见失败：403（无权限）、409 + 业务码 40902（relay_only：服务端不能撤回 / 删除聊天）。 */
#define CC_MSG_DELETE_MAX 500
enum {
    CC_EV_PEER_EVENTS = 96, /* 私聊对方操作记录变了（req 0）：message 为 room_id；payload 同 cc_peer_events_get */
};
/* 撤回（双方不可见）：1 条用 DELETE /rooms/{id}/messages/{mid}，多条用批量接口（旧服务端没有时逐条）。成功 payload：
 * {"room_id","recalled_ids":[…],"skipped":[{"id","reason"}]}，reason 为 not_found / already_deleted / forbidden /
 * owner_message（管理员撤回群主的消息），逐条回落时另有 rejected。1 条失败直接以 CC_EV_FAILED 结束。
 * 私聊的“删除并同时为对方删除”单条消息就是撤回（019 实现决定）。 */
cc_req cc_msg_recall(cc_core *core, const char *room_id, const char *const *message_ids, size_t n);
/* 仅自己删除（自己的所有设备上消失，对方不受影响）。成功 payload：
 * {"room_id","hidden_ids":[…],"skipped_ids":[…],"local_only":bool}；skipped（服务端不认得）同样从本地删掉；
 * relay_only（运行模式已知，或服务端回 40902）时只做本地删除，local_only 为 true。已撤回的占位、保留原文的行也可删。 */
cc_req cc_msg_hide(cc_core *core, const char *room_id, const char *const *message_ids, size_t n);
/* 删除聊天（POST /chats/{id}/delete）：只删自己这边（会话从列表消失，本地消息按删除时间截断，新消息到达时以空历史重新出现）；
 * for_both 仅私聊（同时为对方删除）；leave_group 仅群聊（退出并删除；群主不能）。成功 payload 为服务端响应
 * {"room_id","deleted_at","for_both","left_group","deleted_count"}。归档仍用 cc_chat_set_archived。 */
cc_req cc_chat_delete(cc_core *core, const char *room_id, bool for_both, bool leave_group);
/* 私聊对方操作记录（GET /rooms/{id}/peer-events，需 chat.peer_history_view；未开通时不请求，结果为空）。打开私聊时调用；
 * 收到权益保留的 room_history_cleared 或 friendship_deleted 时核心自动刷新。成功 CC_EV_DONE 与（内容变化时）
 * CC_EV_PEER_EVENTS 的 payload：{"room_id","events":[{"type":"history_cleared"|"chat_deleted"|"friend_removed","at","at_ms"}],
 * "removed_by_peer":bool,"notice":"friend_removed"|"chat_deleted"|"history_cleared"|null}；notice 为顶部提示
 * （对方已删除你 / 对方已删除聊天记录 / 对方已清空聊天记录），null 不提示。403 时缓存清空并推 CC_EV_PEER_EVENTS。 */
cc_req cc_peer_events_load(cc_core *core, const char *room_id);
/* 最近一次结果复制进 buf（任意线程，不做 IO）；没有返回 0（buf 为空串），放不下 CC_ERR_TOO_BIG。退出或换账号后清空。 */
int cc_peer_events_get(cc_core *core, const char *room_id, char *buf, size_t cap);

/* 已删除消息的显示分类（按当前权益；“你撤回了 / 对方撤回了”由界面按 sender_id 区分）。 */
enum {
    CC_MSG_DEL_NONE = 0,                 /* 正常消息 */
    CC_MSG_DEL_RECALLED = 1,             /* 撤回占位（无原文） */
    CC_MSG_DEL_ADMIN = 2,                /* “消息已被管理员撤回”（任何权益都不显示原文） */
    CC_MSG_DEL_PURGED = 3,               /* 其他删除的占位（清空、删号、权益收窄擦除后）：“消息已删除” */
    CC_MSG_DEL_RETAINED_RECALLED = 4,    /* 原文 + “已撤回”标注（只可复制、翻译、仅自己删除） */
    CC_MSG_DEL_RETAINED_PEER_DELETED = 5, /* 原文 + “对方已删除聊天记录” */
    CC_MSG_DEL_RETAINED_PEER_CLEARED = 6, /* 原文 + “对方已清空聊天记录” */
};
int cc_msg_deleted_kind(cc_core *core, const cc_message *m);

/* ---- 编辑消息（T030；协议见 desktop/core/src/msg_delete.h“编辑”）----
 * PATCH /rooms/{room_id}/messages/{message_id} {"content"}。服务端规则：只能编辑本人发的、未删除的纯文本消息（投票除外），
 * 没有编辑时限；relay_only 运行模式拒绝；群里普通成员不能编辑成含 @所有人。iOS / Android 另在客户端隐藏：本地待发 /
 * 失败行、附件、加密消息、E2EE 运行模式、空正文——本节的判定函数与之对齐。
 * cc_msg_edit：text 去首尾空白后提交；正文与本地行相同时不发请求。room_id / message_id 不合法（空、超长、字符集、
 * "local-" 开头）、text 为 NULL、不是合法 UTF-8、去空白后为空或超过 CC_MSG_EDIT_MAX 字节、未登录时返回 0。
 * 成功 CC_EV_DONE payload：{"room_id","message_id","unchanged":bool,"content":新正文,"edited_at":服务端时间或 null,
 * "message"?:服务端 MessageInfo（unchanged 时没有）}；同时窗口与本地缓存的这一行改为新正文、is_edited = true、edited_at，
 * 末条是它时会话列表预览同改（界面照常按代号重取快照）。他端编辑由 WS message_update 走同一套改写（较早的编辑不会覆盖
 * 较晚的）。失败 CC_EV_FAILED（payload 同 CC_FAIL_*，界面只显示 server_message），本地不动；常见：400 + 42201
 * （已删除、不是文本、relay_only 等，server_message 为服务端说明）、403 + 40301（不是本人的消息、@所有人无权限、不在群里）。
 * 可用 cc_cancel 取消（CC_FAIL_CANCELLED）；退出或换账号时以 CC_FAIL_CANCELLED 结束、结果不落地。 */
#define CC_MSG_EDIT_MAX 10000 /* 服务端上限（去首尾空白后的 UTF-8 字节数） */
cc_req cc_msg_edit(cc_core *core, const char *room_id, const char *message_id, const char *text);
/* 同 cc_msg_edit，另带译前原文（original_text，规则同 cc_send_in.original_text）：请求体带 original_text 时服务端更新原文，没带则清空，
 * 所以编辑已翻译的消息要重新带上新原文；成功后窗口与缓存的这一行同步更新（original_text 为 NULL 时清掉本地原文）。 */
cc_req cc_msg_edit_ex(cc_core *core, const char *room_id, const char *message_id, const char *text, const char *original_text);
/* 能否编辑某一行（界面线程；按当前登录用户、运行模式）。返回 CC_EDIT_OK 或第一个不满足的原因。 */
enum {
    CC_EDIT_OK = 0,
    CC_EDIT_DENY_NO_SESSION = 1, /* 未登录（或参数为 NULL） */
    CC_EDIT_DENY_NOT_OWN = 2,    /* 不是本人发的 */
    CC_EDIT_DENY_NOT_SENT = 3,   /* 本地待发 / 失败 / 不确定行（delivery 不是 SENT 或 ID 以 local- 开头） */
    CC_EDIT_DENY_DELETED = 4,    /* 已撤回 / 删除（含保留原文的占位） */
    CC_EDIT_DENY_TYPE = 5,       /* 不是纯文本（图片、文件、语音、视频、图文、投票、贴纸、未知类型） */
    CC_EDIT_DENY_ENCRYPTED = 6,  /* 加密消息，或运行模式 content_audit_mode = e2ee */
    CC_EDIT_DENY_RELAY_ONLY = 7, /* 运行模式 relay_only（服务端拒绝编辑） */
    CC_EDIT_DENY_EMPTY = 8,      /* 正文为空白 */
    CC_EDIT_DENY_MODE_UNKNOWN = 9, /* 运行模式还不知道（FR-027，同 CC_SEND_DENY_MODE_UNKNOWN；取到设置后自动放行） */
};
int cc_msg_edit_check(cc_core *core, const cc_timeline_item *item);
bool cc_msg_can_edit(cc_core *core, const cc_timeline_item *item);
/* ↑ 编辑：窗口里最新一条可编辑（cc_msg_can_edit）的本人消息，指针属于 view（随 view 释放）；没有为 NULL。 */
const cc_timeline_item *cc_timeline_last_editable(cc_core *core, const cc_timeline_view *view);

/* ---- 会话草稿（T030）----
 * 只存本机、按账号隔离（每账号数据目录的 drafts.log，内存镜像 + 存储线程异步落盘）；服务端没有草稿接口，不跨设备同步。
 * 界面线程调用，不阻塞（不读盘）。text 为 NULL 或只有空白（Unicode 空白，同 Swift whitespacesAndNewlines，含 U+200B）
 * 等同删除；原样保存（不去空白），与之前相同时什么都不做。
 * 账号代次 epoch：账号数据每次打开 / 撤下（登录、退出、被动结束、换账号）都会变。界面打开会话时用 cc_draft_get 取草稿
 * 并同时拿到代次（或 cc_draft_epoch），写草稿时原样传回；代次不符（期间换过账号或退出后重登）返回 CC_ERR_ABORTED、
 * 不写——防止旧账号界面迟到的写入落进新账号（两个账号同在一个群时房间 ID 相同）。
 * 会话列表：只有“有无草稿”或摘要（首个非空行，CC_VIEW_DRAFT_PREVIEW 字节）变了才重新发布（行的 draft 与 CC_CHAT_ROW_DRAFT，
 * 界面按 cc_chat_list_generation 重取），不另推事件。界面应防抖：失焦、换会话、发送或停止输入约 300 ms 后再写，不要每次按键都写。
 * 发送成功后清草稿由界面负责（cc_draft_set(…, NULL)）。
 * 清除时机（与 iOS ChatDraftStore“退出即清”一致）：手动退出（cc_auth_logout）、会话被动结束（刷新被拒、封禁、删号、
 * cc_auth_end_passive）、没退出就登录了别的账号——都删掉该账号全部草稿；同一账号重启后照常恢复。
 * 返回：cc_draft_set 0；room_id 不合法或 text 不是合法 UTF-8 为 CC_ERR_INVALID；超过 CC_DRAFT_MAX 为 CC_ERR_TOO_BIG；
 * 未登录或账号数据没打开为 CC_ERR_CLOSED；代次不符 CC_ERR_ABORTED。cc_draft_get 复制进 buf 并返回字节数（没有草稿为 0、
 * buf 为空串），*epoch（可为 NULL）为当前代次；放不下 CC_ERR_TOO_BIG（buf 为空串）；未登录 CC_ERR_CLOSED（*epoch 为 0）。 */
#define CC_DRAFT_MAX (256u * 1024u) /* 单个草稿上限（字节） */
uint64_t cc_draft_epoch(cc_core *core); /* 当前账号数据代次；未登录为 0 */
int cc_draft_set(cc_core *core, uint64_t epoch, const char *room_id, const char *text);
int cc_draft_get(cc_core *core, const char *room_id, char *buf, size_t cap, uint64_t *epoch);

/* ---- 用户资料、在线状态、群资料与成员、共享媒体（T025 / T030）----
 * 缓存只在内存，退出 / 会话结束 / 换账号清空；*_get 与角色查询任意线程可调、不做 IO。服务端合同见 desktop/core/src/profile.h。
 * 头像：资料与成员给出 avatar_object_key / avatar_url，界面用 cc_image_*（CC_IMAGE_USER_AVATAR / CC_IMAGE_ROOM_AVATAR，
 * version 取 object key，没有时 "url:" + avatar_url）下载，复用媒体缓存；本模块不下载。 */
enum {
    CC_EV_USER_PROFILE = 104, /* 某用户资料缓存变了（req 0）：message 为 user_id；用 cc_user_profile_get 重取 */
    CC_EV_PRESENCE = 105,     /* 在线状态变了（req 0）：payload {"user_ids":[…]}；用 cc_presence_get 重取 */
    CC_EV_GROUP_INFO = 106,   /* 某群资料 / 成员 / 公告缓存变了（req 0）：message 为 room_id，code 为 1 时成员变了 */
};

/* 用户资料：GET /users/{id}/card，本人或好友再 GET /users/{id}（简介、手机号、头像 key），再查一次在线状态（失败不影响结果）。
 * 成功 DONE 与 cc_user_profile_get 的 JSON：{"user_id","username","nickname","display_name"(备注 ?? 昵称 ?? 用户名),
 * "remark"|null(好友备注，来自私聊会话),"signature"|null,"phone"|null(服务端按对方隐私设置给出，可能已脱敏；客户端不再处理),
 * "avatar_url"|null,"avatar_object_key"|null,"is_friend","is_self","has_pending_request","pending_direction"|null,
 * "account_deleted"(取自 /users/{id}；资料卡对已注销用户直接 404 40401、缓存删除，所以实际上恒为 false，仅为兼容保留),
 * "restricted"(群成员资料受限 40305：只剩 user_id，presence 恒为 null),"loaded_at_ms",
 * "presence":{"online","last_seen_at"|null,"last_seen_ms"(0 = 没有),"bucket"|null}|null}。
 * 失败：404 + 40401（不存在 / 注销 / 封禁）时缓存删除并推 CC_EV_USER_PROFILE；其他失败（含没有业务码的 404）缓存不动。
 * user_id 不合法或未登录返回 0。friend_profile_updated 推送会改缓存（昵称、用户名、头像）、friendship_deleted 推送会删掉
 * 该用户的缓存（不再是好友，简介 / 手机号 / 备注不能留），都推 CC_EV_USER_PROFILE。
 * 本节所有 user_id / room_id 入参按 ASCII 不区分大小写（内部转小写，服务端 ID 为小写 UUID）。 */
cc_req cc_user_profile_load(cc_core *core, const char *user_id);
/* 复制缓存 JSON 进 buf（presence 取当前在线状态缓存）；没有返回 0（buf 为空串），放不下 CC_ERR_TOO_BIG；返回字节数。 */
int cc_user_profile_get(cc_core *core, const char *user_id, char *buf, size_t cap);

/* 在线状态（POST /users/presence）：ids 去重后 1–200 个，不合法或未登录返回 0。界面按 iOS / Android 轮询：打开私聊 30 s、
 * 会话 / 联系人列表可见 60 s；服务端没有推送。结果里缺席的 id 从缓存删除（不可见或已不相关）。服务端没有此接口（404）时
 * 之后的查询直接以 DONE {"supported":false} 结束、不再请求。成功 DONE payload {"supported":true,"count":n}，有变化时另推
 * CC_EV_PRESENCE。 */
#define CC_PRESENCE_QUERY_MAX 200
enum { CC_LAST_SEEN_NONE = 0, CC_LAST_SEEN_RECENTLY = 1, CC_LAST_SEEN_WITHIN_WEEK = 2, CC_LAST_SEEN_WITHIN_MONTH = 3,
       CC_LAST_SEEN_LONG_AGO = 4 };
typedef struct {
    bool online;
    int64_t last_seen_ms; /* 0 = 不知道（不可见时看 bucket） */
    int bucket;           /* CC_LAST_SEEN_*：服务端只给模糊档位时 */
    int64_t fetched_ms;   /* 本机取到的时间（cc_now_ms 时基之外的墙钟毫秒） */
} cc_presence;
cc_req cc_presence_query(cc_core *core, const char *const *user_ids, size_t n);
/* 0 = 有；1 = 没有（没查过或服务端没返回）；参数不合法 CC_ERR_INVALID。 */
int cc_presence_get(cc_core *core, const char *user_id, cc_presence *out);

/* 群资料与成员：GET /rooms/{id} + GET /rooms/{id}/members（服务端一次给全部）+ GET /rooms/{id}/announcement。打开群会话或
 * 资料面板时调用；WS 推送增量更新已缓存的群（见 profile.h），重连后自动重拉已缓存的群。成员按 群主、管理员、成员 排，
 * 同角色按入群先后。成功 DONE 与 cc_group_info_get 的 JSON：{"room_id","name","description"|null,"avatar_url"|null,
 * "avatar_object_key"|null,"room_type","owner_id"|null,"member_count","my_role"(CC_GROUP_ROLE_*),
 * "announcement":{"content","updated_by","updated_at"}|null,"settings":{"member_can_invite","member_can_pin_messages",
 * "member_can_create_polls","member_can_contact_admins","member_can_add_friends","require_admin_to_add_friends",
 * "join_approval_required","invite_requires_approval","global_mute_enabled","global_mute_until_ms","my_muted",
 * "my_mute_until_ms"}|null（没取到）,"loaded_at_ms"}。公告接口失败（404 以外）不影响整体，
 * announcement 沿用上次。room_id 不合法或未登录返回 0；非成员 403 时缓存删除。 */
cc_req cc_group_load(cc_core *core, const char *room_id);
int cc_group_info_get(cc_core *core, const char *room_id, char *buf, size_t cap);
/* 角色：值与界面 BRIDGE_ROLE_* 相同；UNKNOWN = 群不在缓存里（没加载过，或被挤出缓存——最多缓存 32 个群，挤出时推
 * CC_EV_GROUP_INFO code 1）；NONE = 已加载但不在群里（被移出、未加入）。界面拿到 UNKNOWN 必须按“无管理权限”处理，
 * 并调用 cc_group_load 重新加载（加载完推 CC_EV_GROUP_INFO）。角色查询与读群资料会刷新缓存的最近使用时间。
 * 本人退群（chat_deleted left_group，含本机 cc_chat_delete 退群）与群解散时缓存删除。 */
enum { CC_GROUP_ROLE_UNKNOWN = 0, CC_GROUP_ROLE_MEMBER = 1, CC_GROUP_ROLE_ADMIN = 2, CC_GROUP_ROLE_OWNER = 3,
       CC_GROUP_ROLE_NONE = 4 };
/* 某成员的角色（二分查找，O(log n)，不分配内存）。 */
int cc_group_member_role(cc_core *core, const char *room_id, const char *user_id);
/* 本人角色；owner_id（可为 NULL）复制群主 user_id（不知道为空串）。 */
int cc_group_my_role(cc_core *core, const char *room_id, char *owner_id, size_t cap);
/* 群设置与本人在群里的权限（本地缓存，不请求；同 iOS GroupPolicy）。cc_group_load 时一并取 GET /rooms/{id}/settings，
 * WS group_settings_updated 时就地改全员禁言并重新加载。返回 0；群没加载（role 为 UNKNOWN，界面按无权限处理并调
 * cc_group_load）返回 1；参数不合法 CC_ERR_INVALID。settings_known 为 false（设置接口失败或还没取到）时各 member_can_*
 * 为 false、派生权限只看角色。派生（与 iOS 一致）：can_manage = 群主或管理员；can_invite = can_manage ||（设置已知 && member_can_invite）；
 * can_pin = can_manage || member_can_pin_messages；can_create_polls = can_manage || (角色已知 && member_can_create_polls)；
 * can_mention_all = can_edit_info = can_manage；can_transfer = can_dissolve = 群主；can_send = can_manage 或没有全员禁言、
 * 本人没被禁言（禁言到期的按已解除）。member_can_add_friends / require_admin_to_add_friends / member_can_contact_admins
 * 服务端目前不检查，只给界面展示。 */
typedef struct {
    int role;                  /* CC_GROUP_ROLE_* */
    bool settings_known;
    bool member_can_invite, member_can_pin_messages, member_can_create_polls, member_can_contact_admins;
    bool member_can_add_friends, require_admin_to_add_friends, join_approval_required, invite_requires_approval;
    bool global_mute_enabled;
    int64_t global_mute_until_ms; /* 0 = 不限期 / 没有 */
    bool my_muted;
    int64_t my_mute_until_ms;
    /* 派生 */
    bool can_manage, can_invite, can_pin, can_create_polls, can_mention_all, can_edit_info, can_transfer, can_dissolve;
    bool can_send;
} cc_group_policy;
int cc_group_policy_get(cc_core *core, const char *room_id, cc_group_policy *out);
/* 本人在该会话能否置顶 / 取消置顶（界面据此决定是否给出菜单项）：私聊、收藏夹 1；群里 can_pin 为真 1；普通成员且设置
 * 不允许或不在群里 0；群没加载、或普通成员而设置没取到 -1（界面按不能处理并调 cc_group_load；同 iOS 没有 policy 时为 false）。 */
int cc_message_pin_allowed(cc_core *core, const char *room_id);
/* 成员分页（本地缓存，不请求）：{"room_id","total","offset","items":[{"user_id","username","nickname"|null,
 * "display_name","avatar_url"|null,"avatar_object_key"|null,"role","joined_at"|null}]}；limit 为 0 时取 50、最多 500。
 * 群没加载返回 0（buf 为空串）。 */
int cc_group_members_get(cc_core *core, const char *room_id, size_t offset, size_t limit, char *buf, size_t cap);

/* 共享媒体（GET /rooms/{id}/media，不缓存，同 iOS / Android 只在界面内存）：kind 为 "media"（图片 + 视频）/ "file" /
 * "link" / "voice"；before 为上一页的 next_cursor（首页 NULL）；limit 0 取 50，最多 100。成功 DONE payload 为服务端响应
 * {"kind","available","unavailable_reason"?,"items":[…],"has_more","next_cursor"}（available 为 false 时是 e2ee / relay_only，
 * 界面可退回本地消息推导）。参数不合法或未登录返回 0。附件下载走现有的 cc_image / 附件接口。 */
#define CC_ROOM_MEDIA_CURSOR_MAX 4096 /* before 游标上限（字节）：link 的游标里带整条 URL */
cc_req cc_room_media_load(cc_core *core, const char *room_id, const char *kind, const char *before, int limit);

/* ---- 表情回应、消息置顶与置顶列表、收藏、@所有人（T031）----
 * 服务端合同与本地规则见 desktop/core/src/msg_extras.h。缓存只在内存，退出 / 会话结束 / 换账号清空；*_get 与判定函数
 * 任意线程可调、不做 IO。room_id、message_id 不区分大小写（转小写），本地待发行（local-…）不能回应、置顶或收藏。
 * 失败一律 CC_EV_FAILED（payload 同 CC_FAIL_*，带 server_message：403 无权限、400 已删除 / 不支持的 key 等原样给出）。 */
enum {
    CC_EV_REACTIONS = 110, /* 某条消息的回应缓存变了（req 0）：message 为 room_id，payload {"room_id","message_id"}；
                            * 时间线快照已随之重新发布（打开的会话） */
    CC_EV_PINS = 111,      /* 置顶变了（req 0）：message 为 room_id；payload {"room_id","message_id"|null,"is_pinned"?}：
                            * message_id 非 null 时是某条消息置顶状态变了（本机成功或 pin_update；窗口与本地缓存已改），
                            * 为 null 时是该会话的置顶列表重新取回了；用 cc_pinned_get 重取 */
    CC_EV_FAVORITES = 112, /* 已知收藏状态变了（req 0，本机切换成功或列表取回）：用 cc_message_favorited 重取 */
};
/* 回应：可用的 6 个 key（UTF-8，顺序同 iOS / Android 选择条），返回个数。 */
size_t cc_reaction_keys(const char *const **keys);
/* 切换本人对某条消息某个 key 的回应：执行时按缓存里该 key 的 has_self 决定删除（DELETE）还是添加（POST），不做乐观更新。
 * 成功 DONE payload {"room_id","message_id","reaction_key","added":bool,"reactions":[{"reaction_key","count","has_self",
 * "user_ids":[…]}…]}（服务端最新汇总，count 降序），并写进缓存、重新发布时间线、推 CC_EV_REACTIONS。缓存认为本人有而
 * 服务端说没有（400）时失败并自动重取一次。key 不在 cc_reaction_keys 里、参数不合法或未登录返回 0。 */
cc_req cc_reaction_toggle(cc_core *core, const char *room_id, const char *message_id, const char *reaction_key);
/* 取回某条消息的回应（GET）：成功 DONE payload {"room_id","message_id","reactions":[…]}，写缓存同上。
 * 历史消息 JSON 不带回应：界面打开消息菜单或回应详情时调用；时间线快照里只有缓存过的消息带 reactions。 */
cc_req cc_reactions_load(cc_core *core, const char *room_id, const char *message_id);
/* 缓存的回应（JSON 数组，格式同上）；没缓存返回 0（buf 为空串），放不下 CC_ERR_TOO_BIG，否则返回长度。
 * 时间线快照的 cc_message.reactions（reaction_key / count / has_self）来自同一份缓存。
 * 实时增量（reaction_update）：已缓存的消息就地改（本人的改 has_self，按 user_ids 去重计数）；没缓存而消息在打开的
 * 窗口里时自动取一次。每个账号最多缓存 2048 条消息，超出淘汰最久未用的。 */
int cc_reactions_get(cc_core *core, const char *room_id, const char *message_id, char *buf, size_t cap);
/* 置顶 / 取消置顶（群里普通成员要群设置允许，否则 403）：成功 DONE payload {"room_id","message_id","is_pinned",
 * "pinned_at"|null,"pinned_at_ms","pinned_by"|null}；窗口与本地缓存里这一行的 is_pinned / pinned_at / pinned_by 随之改，
 * 已缓存的置顶列表就地增删，推 CC_EV_PINS。取消没置顶的服务端幂等成功。 */
cc_req cc_message_pin(cc_core *core, const char *room_id, const char *message_id, bool pinned);
/* 置顶列表（GET /rooms/{id}/pinned-messages）：成功 DONE payload {"room_id","messages":[MessageInfo…]}（pinned_at 倒序，
 * 已删除的去掉；relay_only 为空），缓存（最多 64 个会话）并推 CC_EV_PINS。他端 pin_update 时已缓存的会话自动重取。 */
cc_req cc_pinned_load(cc_core *core, const char *room_id);
/* 缓存的置顶列表 {"room_id","loaded_at_ms","messages":[…]}；没加载过返回 0，放不下 CC_ERR_TOO_BIG，否则长度。 */
int cc_pinned_get(cc_core *core, const char *room_id, char *buf, size_t cap);
/* 收藏 / 取消收藏：成功 DONE payload {"room_id","message_id","favorited":bool,"unchanged":bool}（取消一条没收藏的，服务端
 * 404/40401，按已取消成功、unchanged 为 true），推 CC_EV_FAVORITES。没有实时事件：他端的改动要重取列表才知道。 */
cc_req cc_message_favorite(cc_core *core, const char *room_id, const char *message_id, bool on);
/* 收藏列表（GET /messages/favorites，offset 分页）：limit 0 取 50、最多 100，offset >= 0。成功 DONE payload
 * {"items":[{"message_id","room_id","sender_id","content","message_type","message_created_at","message_created_at_ms",
 * "favorited_at","favorited_at_ms"}…],"total","limit","offset","next_offset","has_more"}（收藏时间倒序）；
 * 列表里的消息记为已收藏。参数不合法或未登录返回 0。 */
cc_req cc_favorites_load(cc_core *core, int limit, int offset);
/* 已知收藏状态：1 已收藏，0 已取消，-1 不知道（没取过列表也没切换过；同 iOS 进入会话时取一页 limit 100 再判断）。 */
int cc_message_favorited(cc_core *core, const char *message_id);
/* 正文是否含 @所有人 记号（服务端同款：@ 后为 all / everyone / here / 全体 / 全员 / 所有人 / 全体成员 / 全体人员，
 * 不分大小写；@ 前紧挨 ASCII 字母数字或 _ . + - 不算；token 取 ASCII 字母数字、_ -、非 ASCII 字母数字（与服务端 Rust
 * char::is_alphanumeric 逐字符一致：区段表由 Rust 1.94 生成，Unicode 17），所以「@所有人们」「@all-x」不算，
 * 「@所有人，」「@all.」算）。NULL 为 false。 */
bool cc_text_mentions_all(const char *text);
/* 本人在该会话能否 @所有人（发送 / 编辑含记号的正文，服务端不允许时 403/40301）：私聊、收藏夹 1；群里群主或管理员 1，
 * 普通成员或不在群里 0；群资料没加载（角色 UNKNOWN）返回 -1，界面按不能处理并调 cc_group_load。界面据此决定是否给出
 * @所有人 候选（同 iOS GroupPolicy.canMentionAll、Android canMentionAll）。 */
int cc_mention_all_allowed(cc_core *core, const char *room_id);

/* ---------------------------------------------------------------- 好友、申请、黑名单、举报、我的二维码（T040） */
/* 合同、缓存与 WS 规则见 src/friends.h。请求类接口在未登录或参数不合法时返回 0；结果 CC_EV_DONE / CC_EV_FAILED
 * （服务端拒绝时 payload 同 CC_FAIL_*，带 code 与 server_message；会话变化或 cc_cancel 为 kind "cancelled"）。
 * 读接口任意线程可调、不做 IO：放不下 CC_ERR_TOO_BIG（buf 为空串），没有数据返回 0（buf 为空串），否则返回长度。 */
enum {
    CC_EV_FRIENDS = 115,         /* 好友列表缓存变了（req 0）：payload {"count","source":"cache"|"server","truncated"}；用 cc_friends_get 重取 */
    CC_EV_FRIEND_REQUESTS = 116, /* 好友申请缓存或待处理数变了（req 0）：payload {"pending_incoming"}（-1 不知道） */
    CC_EV_BLOCKED = 117,         /* 黑名单变了（req 0）：payload {"user_id"|null,"blocked"?}（列表整体重取时 user_id 为 null） */
    CC_EV_MY_QR = 118,           /* 我的二维码变了（加载、重置或别的设备重置后 WS 推来，req 0）：payload 同 cc_my_qr_get */
};
/* 好友列表（GET /friends）：整表替换缓存并写进账号目录（下次登录先显示缓存），推 CC_EV_FRIENDS。DONE {"count","truncated"}
 * （超过 5000 个只留前 5000，truncated 为 true，界面应提示；标记随缓存与事件保留）。 */
cc_req cc_friends_load(cc_core *core);
/* {"source":"cache"|"server","loaded_at_ms","truncated","items":[{"user_id","username","nickname"|null,"display_name"（备注 > 昵称 >
 * 用户名）,"remark"|null,"avatar_url"|null,"avatar_object_key"|null,"signature"|null,"status"|null,"account_deleted",
 * "since"|null（成为好友的时间）}]}，按成为好友时间倒序（服务端顺序）。 */
int cc_friends_get(cc_core *core, char *buf, size_t cap);
/* 一个好友（格式同上的列表项）；不是好友或列表没有返回 0 */
int cc_friend_get(cc_core *core, const char *user_id, char *buf, size_t cap);
/* 1 是好友，0 不是，-1 好友列表还没有（没加载过、也没有本机缓存）或参数不合法 */
int cc_friend_is(cc_core *core, const char *user_id);
/* 搜索用户（GET /users/search）：关键字去首尾空白后为空返回 0；limit 0 取 20，超过 50 按 50。DONE {"keyword","items":
 * [{"user_id","username","nickname","display_name","avatar_url","avatar_object_key","signature","account_deleted",
 * "is_friend":bool|null（好友列表没有时 null）}]}。不缓存。 */
cc_req cc_user_search(cc_core *core, const char *keyword, int limit);
/* 待处理的好友申请（收到、发出两张表）：缓存并推 CC_EV_FRIEND_REQUESTS。DONE {"incoming","outgoing","truncated"}（条数；
 * 某个方向超过 5000 只留前 5000，truncated 为 true，待处理数取服务端条数）。 */
cc_req cc_friend_requests_load(cc_core *core);
/* {"loaded_at_ms","pending_incoming","truncated","incoming":[申请],"outgoing":[申请]}，申请 {"id","status","message"|null,"created_at",
 * "responded_at"|null,"is_incoming","user":{对方，字段同搜索结果去掉 is_friend}}；没加载过返回 0。 */
int cc_friend_requests_get(cc_core *core, char *buf, size_t cap);
/* 收到的待处理申请数（WS friend_request_update 或加载结果）；-1 不知道 */
int cc_friend_requests_pending(cc_core *core);
/* 发好友申请（message 可为 NULL，去首尾空白后为空不带）。DONE 为申请（格式同上）。40303 对方不允许、40305 群成员资料
 * 受限、40901 重复、40301 拉黑等以 FAILED 带 code 与 server_message 返回。 */
cc_req cc_friend_request_send(cc_core *core, const char *user_id, const char *message);
/* 接受 / 拒绝收到的申请；撤回发出的申请。DONE 为申请；成功后从缓存去掉，接受后好友列表（有的话）重拉。 */
cc_req cc_friend_request_respond(cc_core *core, const char *request_id, bool accept);
cc_req cc_friend_request_withdraw(cc_core *core, const char *request_id);
/* 改好友备注：去首尾空白、最多 24 个字符（同 iOS），空即删除。DONE {"user_id","remark"|null}；缓存就地改。 */
cc_req cc_friend_remark_set(cc_core *core, const char *user_id, const char *remark);
/* 删好友（DELETE /friends/{id}）：成功或服务端说已不是好友（404，仍为 FAILED）都从缓存删掉。DONE {"user_id"}。 */
cc_req cc_friend_delete(cc_core *core, const char *user_id);
/* 打开与好友的私聊（没有就建）：DONE {"room_id","room_name","room_type","friend_id","friend_name","friend_avatar"?,
 * "friend_avatar_object_key"?}（服务端原样）。会话列表由界面按需 cc_chat_list_sync。 */
cc_req cc_friend_chat(cc_core *core, const char *user_id);
/* 黑名单（GET /users/blocked 分页取全，最多 2000 条）：缓存并推 CC_EV_BLOCKED。DONE {"count","total","truncated"}
 * （取到 2000 条时服务端还有，truncated 为 true，界面应提示；不按 total 比，非法 / 重复项不算）。WS 重连后加载过的重取。 */
cc_req cc_blocked_load(cc_core *core);
/* {"loaded_at_ms","truncated","items":[{"user_id","username","nickname"|null,"display_name","avatar_url"|null,"signature"|null,
 * "blocked_at"}]}（最近拉黑的在前）；没加载过返回 0。 */
int cc_blocked_get(cc_core *core, char *buf, size_t cap);
/* 1 在黑名单，0 不在，-1 黑名单没加载过或参数不合法 */
int cc_user_is_blocked(cc_core *core, const char *user_id);
/* 拉黑 / 解除：DONE {"user_id","blocked"}；推 CC_EV_BLOCKED，黑名单加载过时就地改。拉黑不删好友（服务端不推送）。
 * 拉黑的不是好友时本地没有名字头像：先放占位项，随后自动整表重取（再推一次 CC_EV_BLOCKED）。
 * 解除没拉黑过的：服务端 404，FAILED，缓存里有也删掉。 */
cc_req cc_user_block(cc_core *core, const char *user_id, bool block);
/* 我的二维码（GET /users/me/qr-token；reset 为 true 时 POST …/reset 作废旧码）：DONE 与 cc_my_qr_get
 * {"token","created_at","url","qr_content"}（qr_content 是要编码进二维码的文本）。别的设备重置后 WS user_qr_token_update
 * 自动换上新的并推 CC_EV_MY_QR（旧码已失效）；推送可能在断线期间丢，WS 重连后有二维码的重取。 */
cc_req cc_my_qr_load(cc_core *core, bool reset);
int cc_my_qr_get(cc_core *core, char *buf, size_t cap);
/* 扫码得到的令牌查名片（GET /users/qr/{token}/card）：DONE {"user_id","username","nickname"|null,"display_name",
 * "avatar_url"|null,"is_friend","is_self","pending_direction":"incoming"|"outgoing"|null,"account_deleted"}；
 * 令牌无效或已重置 404。令牌只收 [A-Za-z0-9_-]，最长 128。 */
cc_req cc_qr_card_load(cc_core *core, const char *token);
/* 举报（POST /reports；截图先经 /reports/attachments/signature 直传并 commit）。 */
enum { CC_REPORT_ROOM = 1, CC_REPORT_USER = 2, CC_REPORT_MESSAGE = 3 };
typedef struct {
    int target_type;            /* CC_REPORT_* */
    const char *target_id;      /* 会话 / 用户 / 消息 ID */
    const char *room_id;        /* MESSAGE 必填；USER 可选（共同会话，带最近消息时用） */
    const char *reason;         /* harassment | fraud | inappropriate_content | spam | illegal | other，可为 NULL */
    const char *content;        /* 说明；ROOM / USER 去首尾空白后不能为空 */
    const char *const *screenshots; /* 截图路径（图片，每张 ≤ 10 MiB），最多 4 张（同 iOS） */
    size_t screenshot_count;    /* ROOM / USER 至少 1 张，除非 include_recent_messages */
    bool include_recent_messages;
    const char *snapshot_text;  /* MESSAGE：举报人看到的消息原文，可为 NULL；超过 2000 个字符按码点截 */
    const char *snapshot_type;  /* MESSAGE：消息类型（text / image …），可为 NULL；超过 32 个字符按码点截 */
} cc_report_in;
/* 参数不合法（类型、ID、原因、内容、截图数量 / 扩展名）返回 0。DONE {"report_id","message","screenshots"}；
 * 失败 FAILED，截图阶段的带 "stage":"prepare"|"sign"|"upload"|"commit" 与 "index"；限流 429 / 42901。
 * 带最近消息：非 E2EE 时服务端自取；E2EE / relay_only（服务端没有明文）时核心从该会话打开着的窗口取最近 20 条（已删除、
 * 系统消息、待发行不计；正文按码点截到 2000）作为 context_messages 提交（同 iOS）。会话举报取该会话，其他取 room_id；
 * 此时没有截图、又取不到最近消息（会话没打开，或用户举报没给 room_id）的会话 / 用户举报，服务端会拒绝，核心本地先以
 * FAILED（kind "unknown"，code CC_ERR_INVALID）结束、不发请求。 */
cc_req cc_report_submit(cc_core *core, const cc_report_in *in);

/* ---------------------------------------------------------------- 群管理（T041） */
/* 合同、缓存与 WS 规则见 src/groups.h；权限判定同 iOS GroupPolicy（cc_group_policy_get、cc_group_member_actions）。
 * 请求类接口在未登录或参数不合法时返回 0；结果 CC_EV_DONE / CC_EV_FAILED（服务端拒绝时带 code 与 server_message：
 * 40301 无权限、40401 不存在、40901 冲突等）。管理操作成功后核心让该群的资料缓存（cc_group_load 加载过的）重拉，
 * 界面等 CC_EV_GROUP_INFO 即可，不必自己再调 cc_group_load。读接口任意线程可调、不做 IO：放不下 CC_ERR_TOO_BIG，
 * 没有数据返回 0（buf 为空串），否则返回长度。 */
enum {
    CC_EV_MY_GROUPS = 119,         /* 我的群缓存变了（req 0）：payload {"count","truncated"}；用 cc_my_groups_get 重取 */
    CC_EV_GROUP_INVITATIONS = 120, /* 收到的群邀请变了（req 0）：payload {"count","truncated"}；用 cc_group_invitations_get 重取 */
    CC_EV_GROUP_REMOVED = 121,     /* 本人已不在某群（req 0）：payload {"room_id","reason":"left"|"dissolved"|"kicked"}；
                                      界面关掉该群的资料页 / 管理页（会话列表与群资料缓存核心已处理）。
                                      本机退群 / 解散后服务端事件再来时核心去重（同一群 10 秒内、其间没重新入群
                                      只推一次）；界面处理仍应幂等 */
};
/* 我的群（GET /groups/directory，本人所在的群，收藏的在前、其余按更新时间倒序）：整表替换内存缓存，推 CC_EV_MY_GROUPS。
 * DONE {"count","truncated"}（超过 2000 个只留前 2000，truncated 为 true，界面应提示）。WS 重连后加载过的重拉；
 * 建群、入群、退群、解散、改名改头像、被移出、有人进出（人数）时缓存跟着变。 */
cc_req cc_my_groups_load(cc_core *core);
/* {"loaded_at_ms","truncated","items":[{"room_id","name","description"|null,"avatar_url"|null,"avatar_object_key"|null,
 * "member_count","is_favorited","favorited_at"|null,"my_role"(CC_GROUP_ROLE_*；群资料没加载过为 UNKNOWN)}]}；没加载过返回 0。 */
int cc_my_groups_get(cc_core *core, char *buf, size_t cap);

/* 建群（POST /rooms）：名称去首尾空白后 1–64 个字符，简介可为 NULL（去空白后为空不带，最多 255 个字符），成员 1–199 人
 * （不含本人；去重），avatar_path 可为 NULL（建好后再传，压缩到长边 1024 JPEG 0.85，同 iOS）。DONE {"room":Room,
 * "added_user_ids","invited_user_ids"（对方设置不允许直接拉入，改发邀请）,"rejected_user_ids","rejected":[{"user_id",
 * "reason"}],"avatar":null（没带）|{"ok":true,"avatar_url"}|{"ok":false,"stage","message","status"}}。头像失败不影响建群。
 * 全部被拒（拉黑）服务端 403 40301。 */
typedef struct {
    const char *name;
    const char *description;
    const char *const *member_ids;
    size_t member_count;
    const char *avatar_path;
} cc_group_create_in;
cc_req cc_group_create(cc_core *core, const cc_group_create_in *in);
/* 改群名 / 简介（群主、管理员）：NULL 不改；name 去空白后 1–64 个字符；description 去空白后最多 255 个字符，空串即清空。
 * 两个都 NULL 返回 0。DONE 为服务端 Room。 */
cc_req cc_group_update(cc_core *core, const char *room_id, const char *name, const char *description);
/* 换群头像（群主、管理员）：图片压缩后（压不了照原图）≤5 MiB，直传后提交。DONE {"room_id","avatar_url"}；失败带
 * "stage":"prepare"|"sign"|"upload"|"commit"。 */
cc_req cc_group_avatar_set(cc_core *core, const char *room_id, const char *path);
/* 发布 / 删除公告（群主、管理员）：content 去空白后 1–500 个字符（同 iOS / Android），NULL 删除（没有公告时 404）。
 * DONE {"room_id","content"|null}；群资料缓存里的公告随后更新。 */
cc_req cc_group_announcement_set(cc_core *core, const char *room_id, const char *content);
/* 群规：列表 DONE {"room_id","rules":[{"id","room_id","title","content","creator_id","order_index","is_active",
 * "created_at","updated_at"}]}（不缓存）。保存：rule_id 为 NULL 新建（title、content 必填），否则修改（NULL 不改）；
 * title 去空白后 1–200 个字符，content 去空白后非空；order_index <0 不改，is_active -1 不改。DONE 为规则。删除 DONE
 * {"room_id","rule_id"}。写操作群主、管理员。 */
cc_req cc_group_rules_load(cc_core *core, const char *room_id);
cc_req cc_group_rule_save(cc_core *core, const char *room_id, const char *rule_id, const char *title, const char *content,
                          int order_index, int is_active);
cc_req cc_group_rule_delete(cc_core *core, const char *room_id, const char *rule_id);
/* 群权限开关（群主、管理员）：每项 -1 不改、0 关、1 开；全 -1 返回 0。DONE {"room_id","settings"}（服务端全部开关）。 */
typedef struct {
    int join_approval_required, member_can_invite, invite_requires_approval, member_can_pin_messages;
    int member_can_create_polls, member_can_contact_admins, member_can_add_friends, require_admin_to_add_friends;
} cc_group_settings_in;
void cc_group_settings_in_init(cc_group_settings_in *in); /* 全部置 -1 */
cc_req cc_group_settings_set(cc_core *core, const char *room_id, const cc_group_settings_in *in);
/* 全员禁言开关（群主、管理员）：duration_minutes 0 不限时，最多 525600（一年）。DONE {"room_id","settings"}。 */
cc_req cc_group_global_mute(cc_core *core, const char *room_id, bool enabled, int duration_minutes);
/* 群日志（群主、管理员；游标翻页）：cursor 为 NULL 取第一页，limit 0 取 20、最多 100。DONE {"room_id","logs":[{"id",
 * "room_id","operator_id","target_user_id"|null,"operation_type","operation_data"|null,"created_at"}],"total","has_more",
 * "next_cursor"|null}。has_more 为真却没有新游标时按格式错误 FAILED（不会卡在同一页）。 */
cc_req cc_group_logs_load(cc_core *core, const char *room_id, const char *cursor, int limit);
/* 转让群主（只有群主）：DONE {"room_id","owner_id"}。 */
cc_req cc_group_transfer(cc_core *core, const char *room_id, const char *user_id);
/* 退群：本人是群主时本地 FAILED（kind "forbidden"，先转让或解散），不发请求；服务端说已不是成员（404）也当已退
 * （仍为 FAILED）。解散（只有群主）。成功 DONE {"room_id"}，推 CC_EV_GROUP_REMOVED，会话列表与群资料缓存删掉该群。 */
cc_req cc_group_leave(cc_core *core, const char *room_id);
cc_req cc_group_dissolve(cc_core *core, const char *room_id);

/* 成员操作位：本人对 user_id 能做的操作（本地，按群资料缓存的角色；同 iOS GroupPolicy.memberActions）。本人、群主、
 * 不在群里的人没有操作；管理员只能对普通成员移出、禁言；群主对管理员可撤销管理员、移出、转让，对普通成员可设管理员、
 * 移出、禁言、转让；目标角色未知时同 iOS 按普通成员处理（越权由服务端拒绝）。本人角色与目标角色都取自同一份
 * 群资料缓存：群资料没加载时本人角色也是 UNKNOWN，返回 0——界面打开成员页 / 资料卡时须调 cc_group_load，
 * 收到 CC_EV_GROUP_INFO 后重查；已加载但目标不在成员表（NONE，已退群）也返回 0。 */
enum {
    CC_GROUP_ACT_REMOVE = 1,
    CC_GROUP_ACT_MUTE = 2, /* 禁言与解禁 */
    CC_GROUP_ACT_APPOINT_ADMIN = 4,
    CC_GROUP_ACT_REVOKE_ADMIN = 8,
    CC_GROUP_ACT_TRANSFER = 16,
    CC_GROUP_ACT_BAN = 32, /* 封禁（移出并禁止再加入）：群主与管理员，目标只能是普通成员（服务端拒绝封禁群主 / 管理员） */
};
unsigned cc_group_member_actions(cc_core *core, const char *room_id, const char *user_id);
/* 设 / 撤管理员（只有群主）。移出成员（群主；管理员只能移普通成员）。禁言：hours 0 永久，1–87600 小时（界面常用
 * 1 / 24 / 168 / 720，同 iOS），CC_GROUP_UNMUTE 解禁。DONE {"room_id","result":服务端响应|null}。 */
#define CC_GROUP_UNMUTE (-1)
cc_req cc_group_admin_set(cc_core *core, const char *room_id, const char *user_id, bool admin);
cc_req cc_group_member_remove(cc_core *core, const char *room_id, const char *user_id);
cc_req cc_group_member_mute(cc_core *core, const char *room_id, const char *user_id, int hours);
/* 封禁成员（POST /rooms/{id}/bans，群主 / 管理员，只能封普通成员；服务端把对方移出群并禁止再加入，不能封自己）：reason 可为
 * NULL（最多 GP_REASON_MAX 个码点，超长返回 0），duration_days 0 = 永久，1–36500 天后自动到期。解封 DELETE
 * /rooms/{id}/bans/{user_id}（群主 / 管理员；不在封禁名单 40401）。DONE {"room_id","result":null}，成功后群资料缓存重拉，
 * 界面等 CC_EV_GROUP_INFO。参数不合法或未登录返回 0。404 解封说明对方本就不在名单（界面可当已解除）。 */
cc_req cc_group_ban(cc_core *core, const char *room_id, const char *user_id, const char *reason, int duration_days);
cc_req cc_group_unban(cc_core *core, const char *room_id, const char *user_id);
/* 封禁名单（GET /rooms/{id}/bans，群主 / 管理员，普通成员服务端 403；不缓存）：limit 0 = 50，1–100，超过按 100；
 * cursor 为上一页的 next_cursor（不透明，原样回传；NULL = 第一页）。只列仍生效的封禁，按封禁时间倒序。
 * DONE {"room_id","bans":[{"user_id","username","nickname","avatar_url"|null,"avatar_object_key"|null,"banned_by",
 * "banned_by_username","banned_by_nickname","reason"|null,"banned_at","expires_at"|null（null = 永久）}],"total",
 * "has_more","next_cursor"|null}。has_more 为真却没有新游标（或与本次相同）按格式错误 FAILED（kind "decoding"）。
 * 参数不合法（room_id、游标字符、limit < 0）或未登录返回 0。 */
cc_req cc_group_bans_list(cc_core *core, const char *room_id, const char *cursor, int limit);
/* 禁言名单：DONE {"room_id","result":{"mutes":[…]}}（不缓存）。 */
cc_req cc_group_mutes_load(cc_core *core, const char *room_id);

/* 拉人（群主、管理员，POST members/add）：1–199 人。DONE {"room_id","result":{"added_user_ids","skipped_user_ids"?,
 * "invited_user_ids","rejected_user_ids","rejected","readded_user_ids"?}}。邀请（POST invitations，成员要 member_can_invite；开了
 * invite_requires_approval 的普通成员邀请进审核）：message 可为 NULL，最多 200 个字符。DONE {"room_id","result":
 * {"invitations","pending_approvals","skipped":[{"user_id","reason"}]}}。界面按 cc_group_policy_get 选：can_manage
 * 用拉人，否则用邀请（同 iOS）。 */
cc_req cc_group_members_add(cc_core *core, const char *room_id, const char *const *user_ids, size_t n);
cc_req cc_group_invite(cc_core *core, const char *room_id, const char *const *user_ids, size_t n, const char *message);
/* 成员邀请审核：status pending|approved|rejected|all（NULL 为 pending）；DONE {"room_id","result":{"approvals"}}（管理者
 * 看全部，普通成员只看自己发起的）。审核（群主、管理员）：reason 可为 NULL，最多 200 个字符；DONE {"room_id","result":
 * {"approval","invitation"|null}}。 */
cc_req cc_group_invite_approvals_load(cc_core *core, const char *room_id, const char *status);
cc_req cc_group_invite_approval_review(cc_core *core, const char *room_id, const char *approval_id, bool approve,
                                       const char *reason);
/* 收到的群邀请（待处理，GET /group-invitations?status=pending）：缓存，推 CC_EV_GROUP_INVITATIONS；WS group_invitation
 * 到来时自动重拉（没加载过也拉），重连后加载过的重拉。DONE {"count","truncated"}。 */
cc_req cc_group_invitations_load(cc_core *core);
/* {"truncated","items":[{"id","room_id","room_name","room_avatar_url"|null,"inviter_id","inviter_name","invitee_id",
 * "message"|null,"status","invited_at","responded_at"|null,"expires_at"}]}；没加载过返回 0。 */
int cc_group_invitations_get(cc_core *core, char *buf, size_t cap);
int cc_group_invitations_pending(cc_core *core); /* 待处理条数；没加载过 -1 */
/* 接受 / 拒绝：room_id 可为 NULL（从缓存找；缓存里没有又没给时本地 FAILED）。接受即入群：会话列表重同步、我的群重拉。
 * 成功从缓存去掉；失败（过期、已处理）重拉列表。DONE {"room_id","result":null}。 */
cc_req cc_group_invitation_respond(cc_core *core, const char *invitation_id, const char *room_id, bool accept);

/* 入群申请（群主、管理员）：DONE {"room_id","result":{"requests":[{"id","room_id","applicant_id","message"|null,
 * "status"(0 待审 / 1 通过 / 2 拒绝),…}]}}。审核：reason 可为 NULL，最多 200 个字符；DONE {"room_id","result":{"request"}}。
 * 通过不等于入群：申请人要再调 cc_group_join（预览状态为 approved 时）。 */
cc_req cc_group_join_requests_load(cc_core *core, const char *room_id);
cc_req cc_group_join_request_review(cc_core *core, const char *room_id, const char *request_id, bool approve,
                                    const char *reason);
/* 申请入群（message 可为 NULL，最多 200 个字符）：DONE {"room_id","result":{"request"}}。申请通过后进群：DONE
 * {"room_id","result":{"ok"}}，会话列表重同步、我的群重拉。 */
cc_req cc_group_join_apply(cc_core *core, const char *room_id, const char *message);
cc_req cc_group_join(cc_core *core, const char *room_id);

/* 邀请链接（群主、管理员；最多 20 条有效）：列表 DONE {"room_id","result":{"links":[{"id","room_id","code","created_by",
 * "expires_at"|null,"max_uses"|null,"used_count","require_review","revoked_at"|null,"created_at","status"}],
 * "max_active_links"}}（分享文本由界面拼 https://www.imchatly.com/g/<code>）。新建：expires_in_seconds 0 不过期或 60–31536000，max_uses 0 不限或 1–100000。重置（作废旧码换
 * 新码）DONE {"room_id","result":{"revoked","link"}}。删除 DONE {"room_id","result":null}。 */
cc_req cc_group_invite_links_load(cc_core *core, const char *room_id);
cc_req cc_group_invite_link_create(cc_core *core, const char *room_id, int64_t expires_in_seconds, int max_uses,
                                   bool require_review);
cc_req cc_group_invite_link_reset(cc_core *core, const char *room_id, const char *link_id);
cc_req cc_group_invite_link_delete(cc_core *core, const char *room_id, const char *link_id);
/* 从文本取邀请码（纯函数）：裸码（22 个 [A-Za-z0-9_-]）或 http(s)://www.imchatly.com/g/<code>（a.imchatly.com 同，
 * 可带 / ? # 尾巴，首尾空白忽略）。成功返回 22 并写 out（cap ≥ 23），否则 0。 */
int cc_group_invite_code_parse(const char *text, char *out, size_t cap);
/* 预览（扫码或点链接；text 同上）：DONE {"code","state","room_id"|null,"preview":{"code","status","require_review",
 * "room":{"id","name","avatar_url","member_count"}|null,"is_member","is_banned","pending_review"},"join_request"|null}。
 * state 按顺序（同 iOS，只按 preview.status 判断）：member（已在群里）> banned > dissolved > expired > full >
 * revoked（含服务端新增的未知状态）> approved（申请已通过，调 cc_group_join）> pending（等审核）>
 * require_review（加入会提交申请）> joinable。服务端只在 active / full 时带 room，其余 room 与 room_id 为 null。 */
cc_req cc_group_invite_link_preview(cc_core *core, const char *text);
/* 经链接加入：DONE {"result":"joined"|"pending_review","room_id","join_request"?}；joined 时会话列表重同步、我的群重拉。
 * 已在群里 409 40903、被封禁 403 40304、链接失效 410 41001–41004（FAILED 带 code）。 */
cc_req cc_group_invite_link_join(cc_core *core, const char *text);

/* ---------------------------------------------------------------- 缓存管理与自动下载（022 T050）
 * 缓存统计与清理（异步，绑定提交时的会话；账号数据没打开时只统计图片管线、其余为 0）。类别掩码： */
enum {
    CC_CACHE_IMAGES = 1u << 0,    /* 图片/缩略图：头像、群头像、附件图、链接预览封面（media/ 图片管线缓存） */
    CC_CACHE_DOWNLOADS = 1u << 1, /* 附件下载：自动下载的图片与文件（账号目录 dl-cache/files） */
    CC_CACHE_MEDIA = 1u << 2,     /* 语音/视频：自动下载的语音与视频（dl-cache/media） */
    CC_CACHE_STICKERS = 1u << 3,  /* 贴纸图片 */
    CC_CACHE_OTHER = 1u << 4,     /* 其他：上传临时文件（清理只删 10 分钟前的） */
    CC_CACHE_ASR = 1u << 5,       /* 离线语音识别模型与本地转写缓存 */
    CC_CACHE_ALL = (1u << 6) - 1,
};
/* 自动下载（022 T050）。偏好见 cc_app_prefs.auto_dl / auto_dl_max_mb（存 prefs.json 的 "auto_download" 对象）。
 * iOS 的 shouldAutoDownload 只是一个布尔（autoDownloadMedia），没有网络类型 × 媒体 × 会话的矩阵；桌面端按
 * “图片/语音/视频/文件 × 私聊/群聊 + 大小上限”做。
 * cc_auto_download_should：当前偏好下，这种附件要不要自动下载。media 为 CC_AD_*，is_group 为群聊（其余按私聊），
 * size_bytes 为附件大小（0 = 不知道：有大小上限时不自动下载）。上限对四种类型一视同仁。核心未建好返回 false。
 * 自动下载：核心在收到他人新消息（WS 推送，会话列表里已有的会话，重复与更旧的消息不处理；自己发的、系统消息不处理）时，
 * 对满足条件的附件排队下载到账号目录的 dl-cache（不进用户下载目录，清理缓存只清这里；“另存为”仍用 cc_attachment_download）。
 * 图片与文件放 dl-cache/files（缓存类别“下载”），语音与视频放 dl-cache/media（缓存类别“语音视频”）。已经下过的不再下。
 * 进度与结果走 CC_EV_DOWNLOAD_PROGRESS / DONE / FAILED（req 是核心内部排的，界面按 req 找不到时忽略即可）。
 * cc_auto_download_path：这个附件已经自动下载好了吗？是则把路径写进 out（UTF-8）并返回 true（界面可直接用它打开，不必再下载）。
 * 过期（缓存被清理）后返回 false。 */
bool cc_auto_download_should(cc_core *core, int media, bool is_group, uint64_t size_bytes);
/* 打开会话时补下载（对照 Android autoDownloadMissingAttachments）：对该会话时间线窗口里已加载的他人消息的附件，按与新消息
 * 相同的偏好矩阵与大小上限排后台下载（落点、类别同上），已在缓存里的、已在下载或排队中的跳过；删除的、自己发的、本地待发行的不处理。
 * 每次最多排 40 个（从最新往前）。DONE {"queued":N,"skipped":M}；会话已换则 queued 为 0。同一会话已有未执行或正在执行的补下载
 * 时不重复排队，返回那一条的请求号。后台下载（含新消息的自动下载）同时最多 2 个进行，其余排队，不挡上传与手动下载。
 * 需要先 cc_timeline_acquire 过该会话（时间线窗口在核心里）。未登录或参数不合法返回 0。 */
cc_req cc_auto_download_room(cc_core *core, const char *room_id, bool is_group);
/* 取消该会话还没下完的后台下载（排队与进行中，离开会话时调）；返回取消的个数。已排上的补下载命令用 cc_cancel。 */
int cc_auto_download_cancel_room(cc_core *core, const char *room_id);
bool cc_auto_download_path(cc_core *core, const char *room_id, const char *key, const char *name, char *out, size_t cap);
/* 按需下载视频/语音时的持久化落盘目标（<acct>/dl-cache/media|files/<hash>/<safe_name>），确保重启与超出界面下载记录后仍命中。 */
bool cc_auto_download_dest(cc_core *core, const char *room_id, const char *key, const char *name, bool is_media, char *out, size_t cap);

/* 统计：DONE {"images","downloads","media","stickers","other","total"}（字节数） */
cc_req cc_cache_stats(cc_core *core);
/* 清理 categories 里的类别（CC_CACHE_ALL 为全部）：DONE 同上、为清理后的字节数，另带 "freed"（释放的字节数）。
 * 绝不删：本地消息数据库、用户“另存为”/下载到下载目录的文件（不在账号目录里）、偏好；
 * 清理图片/贴纸后再请求会重新下载。categories 为 0 返回 0。 */
cc_req cc_cache_clear(cc_core *core, unsigned categories);

/* ---------------------------------------------------------------- 贴纸（022 T034）
 * 合同与缓存规则见 src/stickers.h。命令都绑定提交时的会话：期间退出、会话结束或换账号以 CC_FAIL_CANCELLED 结束。
 * 我的贴纸包登录后先从账号目录的缓存载入（source "cache"），cc_sticker_packs_load 拉服务端整表替换（source "server"）；
 * 实时连接重连后加载过的自动重拉。变化时推 CC_EV_STICKER_PACKS。 */
enum {
    CC_EV_STICKER_PACKS = 122, /* 我的贴纸包变了（req 0）：payload {"count","items","source":"none"|"cache"|"server","truncated"}；
                                * 用 cc_sticker_packs_get 重取 */
};
/* 拉我的贴纸包：DONE {"count","items","truncated"}（包最多 200 个、贴纸合计最多 10000 个，超出只留前面的） */
cc_req cc_sticker_packs_load(cc_core *core);
/* 读缓存：{"source","loaded_at_ms","truncated","packs":[{"id","name","description"|null,"icon_object_key"|null,"pack_type",
 * "items":[{"id","name"|null,"image_object_key"|null,"sort_order"}]}]}（服务端顺序）。贴纸缩略显示用
 * cc_image_request（CC_IMAGE_STICKER，owner = 包 id，version = image_object_key）；image_object_key 为 null 的贴纸
 * 显示占位、不能发送。返回写入长度；cap 不够 CC_ERR_TOO_BIG（buf 置空串）。 */
int cc_sticker_packs_get(cc_core *core, char *buf, size_t cap);
/* 可添加的包 / 搜索（keyword 去首尾空白后 1–256 字节）：DONE {"packs":[{"id","name","description","icon_object_key",
 * "pack_type","added":true|false|null}],"truncated"}；added 按我的贴纸包缓存判断（还没加载过为 null）。 */
cc_req cc_sticker_packs_available(cc_core *core);
cc_req cc_sticker_packs_search(cc_core *core, const char *keyword);
/* 添加 / 移除：成功后整表重拉（移除先就地删掉并推事件），DONE {"pack_id","op":"add"|"remove","reloaded":bool}
 * （reloaded false：服务端已成功、重拉失败，缓存可能是旧的）。包不存在 404、未启用 400、没添加过 404（FAILED）。 */
cc_req cc_sticker_pack_add(cc_core *core, const char *pack_id);
cc_req cc_sticker_pack_remove(cc_core *core, const char *pack_id);
/* 发贴纸（同 iOS）：贴纸须在我的贴纸包缓存里且有原图对象键；核对同 cc_send_files（cc_send_check 不允许时返回 0）。
 * 走附件上传链：上传线程上取原图（磁盘缓存 7 天 → GET /emoji-packs/download-url 换签名 → 下载）到账号临时目录，原样上传
 * （不压缩、字节与原图一致；按文件头定 name / mime），图片附件带 "extra":{"sticker":{"pack_id","item_id"}} 发出。
 * 服务端以 400 / 403 拒绝贴纸（不在包里、包停用或没添加、原图对不上）时去掉贴纸标记、用同一幂等键按普通图片再发一次。
 * 待发行、进度、结果、取消 / 重发 / 丢弃同 cc_send_files；待发行在取到原图前 local_path 指向的文件还不存在（界面显示
 * 占位或用 CC_IMAGE_STICKER 显示），附件 extra.sticker 标明是贴纸。原图取不到：FAILED，reason sticker_not_found
 * （不存在或无权访问）/ sticker_fetch（网络等，可重发）/ sticker_format（格式不认识）。参数不合法返回 0。 */
cc_req cc_send_sticker(cc_core *core, const char *room_id, const char *pack_id, const char *item_id,
                       const char *quoted_message_id, char *local_id, size_t cap);

/* ---------------------------------------------------------------- 用户设置（022 T050，服务端保存的部分）
 * 合同与规则见 src/usersettings.h。外观、字号、发送键、语言、代理等纯本机设置仍走 cc_prefs_* / cc_user_prefs_*。
 * 命令都绑定提交时的会话：期间退出、会话结束或换账号以 CC_FAIL_CANCELLED 结束。
 * 设置登录后先从账号目录的缓存载入（source "cache"），cc_user_settings_load 拉服务端；别的设备改了（WS
 * user_settings_update）自动合并；实时连接重连后加载过的自动重拉。变化（含乐观更新与回滚）时推 CC_EV_USER_SETTINGS。 */
enum {
    CC_EV_USER_SETTINGS = 123, /* 用户设置变了（req 0）：payload {"source","pending":在途修改的字段数}；用 cc_user_settings_get 重取 */
};
/* 拉服务端设置：DONE {"settings":{…},"updated_at","supported":true}；老服务端（404 / 405）DONE {"supported":false}
 * （界面隐藏这些开关）。 */
cc_req cc_user_settings_load(cc_core *core);
/* 读缓存：{"source":"none"|"cache"|"server","supported":true|false|null,"updated_at"|null,"pending":["键"…],
 * "settings":{"last_seen_visibility","phone_visibility","friend_request_policy","group_invite_policy"（0 所有人 /
 * 1 仅联系人 / 2 没有人），"discoverable_by_phone","read_receipts_enabled","notify_private","notify_group",
 * "notify_show_preview","link_preview_enabled","translate_receive_auto","translate_keep_original"（bool），
 * "translate_target_lang"（"zh"|"en"|"es"|null），"translate_skip_langs"（["zh"…]）}}（只含已知的键；界面显示
 * settings 里的值，pending 里的键可显示“保存中”）。返回写入长度；cap 不够 CC_ERR_TOO_BIG。 */
int cc_user_settings_get(cc_core *core, char *buf, size_t cap);
/* 修改（patch_json 为只含要改的键的对象，取值见上；语言码可带地区，核心规范成 zh / en / es 并去重，skip 最多 20 个）：
 * 立即乐观更新并推事件，再 PATCH 服务端；成功 DONE 同 load（以服务端回的完整设置为准），失败 FAILED 并逐字段回滚
 * （之后又被改过的字段不回滚）。设置还没加载过（缓存也没有）、未登录、键或取值不合法返回 0。 */
cc_req cc_user_settings_patch(cc_core *core, const char *patch_json);
/* 参数校验结果（cc_user_settings_patch 与 cc_privacy_exceptions_set 返回 0 时，界面用下面两个校验函数区分原因）。 */
enum {
    CC_US_CHECK_OK = 0,
    CC_US_CHECK_INVALID = 1,  /* 不是对象 / 数组、未知或重复键、类型或取值不合法、语言码不在白名单 */
    CC_US_CHECK_TOO_MANY = 2, /* translate_skip_langs 超过 20 个（按去重前），或例外名单去重后超过 200 个 */
    CC_US_CHECK_BAD_ID = 3,   /* 例外名单里有不是 UUID 的项 */
    CC_US_CHECK_SELF = 4,     /* 例外名单里有本人 */
    CC_US_CHECK_OVERLAP = 5,  /* 两张表有同一个人 */
};
/* 只校验修改内容（不看登录与加载状态）：返回 CC_US_CHECK_*。 */
int cc_user_settings_patch_check(const char *patch_json);
/* 只校验例外名单（本人按当前登录账号；未登录不查本人）：返回 CC_US_CHECK_*。 */
int cc_privacy_exceptions_check(cc_core *core, const char *always_allow_json, const char *never_allow_json);
/* 通知一键重置（notify_* 回 true，全部会话免打扰回默认）：DONE 同 load 另带 "rooms_reset"；rooms_reset > 0 时会话列表
 * 自动重同步。 */
cc_req cc_user_notifications_reset(cc_core *core);
/* 隐私例外名单（rule：1 手机号可见、2 按手机号找到我、3 拉我进群；load 的 0 为全部）：
 * load DONE {"rules":[{"rule","always_allow":[user_id…],"never_allow":[…]}]}；set 整体替换两张表（JSON 用户 ID 数组，
 * NULL 或 "" 为空表；去重后各 ≤200、两表不相交、不含本人，不合法返回 0），DONE 为单条规则。服务端没有推送：改完界面
 * 用 DONE 的结果刷新。 */
cc_req cc_privacy_exceptions_load(cc_core *core, int rule);
cc_req cc_privacy_exceptions_set(cc_core *core, int rule, const char *always_allow_json, const char *never_allow_json);
/* 隐私政策（lang 为 NULL / "" 时按 es；只取两字母主码）：DONE {"key","title","content","updated_at"}。 */
cc_req cc_privacy_policy_load(cc_core *core, const char *lang);

/* ---------------------------------------------------------------- 会话工具（022 T035）
 * 合同与规则见 src/chat_tools.h。命令都绑定提交时的会话：期间退出、会话结束或换账号以 CC_FAIL_CANCELLED 结束。
 * 参数不合法、未登录返回 0。失败的 FAILED 带服务端 status / code / message（翻译按 message 的 translation.* 分类）。 */

/* 投票（仅群聊；群设置 can_create_polls 由界面先判断）：问题去首尾空白后 1–500 字符，选项 2–12 个、每个 1–200 字符。
 * create / load 的 DONE：{"message_id"?（仅 create）,"poll":{"id","room_id","message_id","creator_id","question",
 * "multiple","closed","closed_at","created_at"},"options":[{"id","label","position","vote_count"}],
 * "my_option_ids":[…],"total_votes"}（total_votes 是各选项票数之和，多选时是人次）。
 * vote 整体替换本人的选择（单选只能 1 个，服务端校验）；vote / unvote / close 的 DONE {"poll_id"}，之后界面 cc_poll_load
 * 刷新。实时：CC_EV_WS_EVENT（code CC_WSE_POLL_UPDATE，payload {"room_id","poll_id"}）只是通知，界面对可见的投票重新 load。 */
cc_req cc_poll_create(cc_core *core, const char *room_id, const char *question, const char *const *options, size_t n,
                      bool multiple);
cc_req cc_poll_load(cc_core *core, const char *poll_id);
/* 实时更新：收到 poll_update 后核心自己拉最新结果、更新投票缓存，再推 CC_EV_POLL_UPDATE（req 0，message 为 room_id，
 * payload {"poll_id","room_id","result":<与 cc_poll_load 的 DONE 同形>|null}；拉取失败缓存作废、result 为 null，界面可再
 * cc_poll_load）。CC_EV_WS_EVENT 仍照常推出。create / load 的结果同样写入缓存，vote / unvote / close 成功后该投票的缓存作废。
 * cc_poll_cached 读缓存（当前会话最近 32 个投票）：返回写入长度，没有返回 0（buf 置空），cap 不够 CC_ERR_TOO_BIG。 */
enum { CC_EV_POLL_UPDATE = 124 };
int cc_poll_cached(cc_core *core, const char *poll_id, char *buf, size_t cap);
cc_req cc_poll_vote(cc_core *core, const char *poll_id, const char *const *option_ids, size_t n);
cc_req cc_poll_unvote(cc_core *core, const char *poll_id);
cc_req cc_poll_close(cc_core *core, const char *poll_id); /* 仅创建者 */

/* 消息搜索（服务端）：room_id 为 NULL 时搜全部会话；query 去首尾空白后 1–200 字节；message_type 为 NULL 或
 * text / image / file / system / video / audio / mixed；limit 0 为 50，最多 100；按 offset 翻页。
 * DONE {"results":[{"id","room_id","room_name","sender_id","sender_name","content","message_type","timestamp"}],
 * "has_more","next_offset","total"|null}；服务端不给高亮，界面自己按 query 标。加密 / 仅转发模式不发请求，
 * DONE {"unavailable":"e2ee"|"relay_only","results":[],"has_more":false}。 */
cc_req cc_msg_search(cc_core *core, const char *room_id, const char *query, const char *message_type, int offset, int limit);

/* 翻译是否可用：DONE {"available","provider"|null}；加密模式不问服务端，DONE {"available":false,"reason":"e2ee"}。 */
cc_req cc_translate_status(cc_core *core);
/* 单条翻译：source 为 NULL 或 "auto" 或 zh / en / es（兼容 zh-CN 等，同服务端白名单），target 为 zh / en / es；原文
 * 去空白非空、≤5000 字符。room_id 与 message_id 同给时按消息缓存在账号数据里（持久化明文模式才落盘；refresh 为 true
 * 跳过缓存、要服务端重译）。DONE {"text","source"（auto 时为识别出的语言）,"target","provider"|null,"cached",
 * "local"（本机缓存命中或源与目标相同、没请求服务端）}。 */
cc_req cc_translate_text(cc_core *core, const char *text, const char *source, const char *target, const char *room_id,
                         const char *message_id, bool refresh);
/* 同 cc_translate_text，另可传入只读对话上下文 JSON 数组（[{"role":"peer"|"self"|"reply","text":"..."}]；
 * NULL 或空数组时与单句翻译完全一致，仍沿用原有的本地缓存键）。 */
cc_req cc_translate_text_ctx(cc_core *core, const char *text, const char *source, const char *target, const char *room_id,
                             const char *message_id, bool refresh, const char *context_json);
/* 按会话的接收自动翻译：mode 0 跟随账号设置、1 开、2 关；peer_lang 为对方语言（NULL / "" 为不指定）。
 * DONE {"room_id","translate_mode","translate_peer_lang"|null}；成功后会话列表自动重同步（摘要里的 translate_mode /
 * translate_peer_lang 随之更新）。 */
cc_req cc_room_translation_set(cc_core *core, const char *room_id, int mode, const char *peer_lang);

/* 链接预览解析（服务端抓取，客户端不访问原网页）：url 去首尾空白后只 http / https、≤2048 字节、不带用户名密码。
 * DONE {"status":"ok"|"no_preview"|"failed"|"blocked","url"（规范化后）, ok 时另有 "title","description","site_name",
 * "image_url"（1 小时签名地址）,"image_width","image_height","preview_token"}；老服务端 DONE {"status":"unsupported"}。
 * 发送时把 preview_token 放进 cc_send_in.link_preview_token（正文须仍包含该链接；用户设置 link_preview_enabled 关时
 * 界面不要解析）。收到的消息里 text 部件 extra.link_preview 是服务端快照（url/title/description/site_name/image_key/…）。 */
cc_req cc_link_preview_resolve(cc_core *core, const char *url);

/* 清空聊天记录（对所有成员生效：私聊任一方、群聊仅群主；仅转发模式服务端 400）：DONE {"room_id","deleted_count"}。
 * 本地时间线与会话列表按随后推来的 room_history_cleared 清理（发起人自己也收到），另外会话列表立即重同步一次。 */
cc_req cc_chat_clear(cc_core *core, const char *room_id);

/* ---------------------------------------------------------------- 账号页（022 T050）
 * 合同与规则见 src/account.h。命令都绑定提交时的会话：期间退出、会话结束或换账号以 CC_FAIL_CANCELLED 结束。
 * 参数不合法、未登录返回 0。失败的 FAILED 带服务端 status / code / message；上传类另带 "stage"
 * （prepare / sign / upload / commit / submit），反馈截图带 "index"、诊断日志带 "purpose":"diagnostic_log"。 */

/* 改资料：nickname / signature 为 NULL 表示不改（不能都 NULL）。昵称去首尾空白后 1–50 字符；个人简介去首尾空白后
 * ≤70 字符（"" 为清空）。DONE：服务端回的完整用户对象，同时更新会话里的用户信息（cc_session_get 的 generation 加一）。 */
cc_req cc_me_profile_update(cc_core *core, const char *nickname, const char *signature);
/* 换头像：path 为本机图片（按扩展名判断）。长边 1024、JPEG 0.85 压缩后上传（≤5 MB）。
 * DONE {"avatar_url"（服务端签名下载地址）|null,"user"（刷新后的用户对象，刷新失败为 null）}；成功后会话里的用户信息
 * 随之更新。 */
cc_req cc_me_avatar_set(cc_core *core, const char *path);
/* 头像裁剪（界面的裁剪框确认后调用，同步、界面线程用也可：只处理一张图）：把 src 按 EXIF 方向转正后，取以 (cx, cy)
 * 为中心的正方形（cx、cy 为占转正后宽、高的比例 0..1；side 为边长占 min(宽, 高) 的比例，(0, 1]；超出图片的部分平移回图内），
 * 缩到边长不超过 out_px（<= 0 取 1024，只缩小）后写到 dst（覆盖）：dst 以 .png 结尾写 PNG（保留透明），否则写 JPEG 质量 85（透明处铺白底）。
 * 返回 0 成功；1 本平台没有系统图片编解码或格式不支持；2 图片损坏；3 读写文件失败；4 内存不足；5 参数不合法。 */
int cc_image_crop_square(const char *src, double cx, double cy, double side, int out_px, const char *dst);
/* 改密码：旧密码非空；新密码 6–128 字节且不同于旧密码。核心只在命令里持有密码，用完清零。DONE {"changed":true}。
 * 旧密码错：FAILED status 400、code 42201。不吊销任何会话（本机与其他设备都保持登录）。 */
cc_req cc_me_password_change(cc_core *core, const char *old_password, const char *new_password);
/* 设备列表：DONE {"devices":[{"device_id","device_name","platform","last_seen_at","created_at","revoked_at"|null,
 * "current"}]}（服务端顺序）。 */
cc_req cc_devices_load(cc_core *core);
/* 下线一台设备（不能是本机：本机用 cc_auth_logout，传本机 ID 返回 0）。DONE {"device_id","already"（之前已撤销）}。 */
cc_req cc_device_revoke(cc_core *core, const char *device_id);
/* 下线其他全部设备（服务端没有批量接口：列表后逐台撤销，跳过本机与已撤销的）。DONE {"revoked","failed"}；
 * failed > 0 时界面提示后 cc_devices_load 刷新。 */
cc_req cc_devices_revoke_others(cc_core *core);
/* 登录记录（本人，按时间倒序）：limit 0 为 20，最多 100。DONE {"items":[{"id","ip_address","user_agent","login_method",
 * "login_at","logout_at","session_duration","success","failure_reason","device_info"|null,"location_info"|null}],
 * "has_more"（满页即 true）,"next_offset"}。 */
cc_req cc_login_history_load(cc_core *core, int offset, int limit);
/* 删除账号（不可恢复；界面先二次确认）。成功：先 DONE {"deleted":true}，随后本机会话按账号已删除结束——推
 * CC_EV_SESSION_ENDED（code CC_SESSION_ACCOUNT_DELETED），同手动退出清掉该账号的本机缓存。 */
cc_req cc_account_delete(cc_core *core);

/* ---- 输入状态（“正在输入”，022 D14；口径同 iOS ChatTyping / Android ChatTyping）----
 * 服务端协议：客户端发 {"type":"typing","room_id","is_typing"}（连接须已订阅该房间；同连接同房间同状态 1200 ms 内重复帧被丢弃），
 * 服务端向房间广播 typing_update {room_id,user_id,is_typing,expires_in_ms}（true 时 6000），不按隐私开关过滤，不排队、不补拉。
 *
 * 上报：界面在输入框文本变化时调 cc_chat_typing_input（has_text = 文本含非空白字符；载入草稿写进输入框的那次变化不要调）。
 * 核心发 true（同会话 3 s 节流），并在最后一次输入 5 s 后、has_text 为 false（清空、纯空白）、切换会话（先给旧会话发 false）、
 * 重连就绪、退出登录、隐私开关（cc_app_prefs.typing_status）关闭时发 false；开关关闭时不发 true。发送（cc_send_*）、离开会话时界面
 * 调 cc_chat_typing_stop。发送是异步的（会话线程最迟约 100 ms 内发出），连接没就绪时丢弃，不补发。
 * 显示：核心处理 typing_update：按房间记录“谁在输入 + 过期时间”（expires_in_ms 缺省 6 s、上限 15 s、≤ 0 按缺省；忽略本人；
 * false 立即移除），到期由核心定时清除。有人在输入的会话行带 CC_CHAT_ROW_TYPING，每次集合变化（含过期）都会重新发布会话列表快照
 * （generation 递增、唤醒界面）；没有单独的事件。重连、会话结束后全部作废。 */
void cc_chat_typing_input(cc_core *core, const char *room_id, bool has_text);
/* 收尾：room_id 为 NULL 时不论哪个会话，否则只在它是正在宣告的会话时；没宣告过的什么都不发。 */
void cc_chat_typing_stop(cc_core *core, const char *room_id);
/* 某会话正在输入的用户 ID（JSON 字符串数组，按开始输入的先后，最多 n 个，n ≤ 64），没人为 "[]"；返回总人数（可大于 n），
 * 放不下 buf 返回 CC_ERR_TOO_BIG。显示名由界面按群成员 / 用户资料解析。 */
int cc_chat_typing_users(cc_core *core, const char *room_id, size_t n, char *buf, size_t cap);

/* 反馈 */
typedef struct {
    const char *content;              /* 去首尾空白后 1–2000 字符 */
    const char *contact;              /* 可为 NULL；去首尾空白后 ≤200 字符 */
    const char *category;             /* NULL 或 experience / feature / performance / other */
    const char *const *screenshots;   /* 本机图片路径，最多 4 张、每张 ≤10 MB（不压缩） */
    size_t n_screenshots;
    const char *log_path;             /* 诊断日志（例如 cc_log_export_zip 的输出），可为 NULL；.zip / .gz / .txt / .log /
                                       * .json，≤5 MB */
    const char *client_info_json;     /* 可为 NULL；只保留 app_version / build / platform / os / model / network 的字符串值
                                       * （超过 128 字符截断）；app_version、platform 缺省取核心配置 */
} cc_feedback;
/* 提交反馈：依次上传截图与日志（签名 → PUT → commit），再 POST /feedbacks。DONE {"feedback_id"}。 */
cc_req cc_feedback_submit(cc_core *core, const cc_feedback *in);

/* 管理后台指定账号诊断日志上报请求（测试账号可静默自动上传，普通账号须用户弹窗确认）。
 * 收到非静默任务时推 CC_EV_DIAG_LOG_PROMPT（req 0，message 为 request_id，
 * payload {"id","days","reason":string|null}）。 */
enum { CC_EV_DIAG_LOG_PROMPT = 125 };
void cc_diag_log_check_pending(cc_core *core, bool force);
/* 用户响应非静默上报弹窗：accept = true 打包最近 days 天日志上传并 complete，false 调 decline。 */
cc_req cc_diag_log_respond(cc_core *core, const char *request_id, bool accept, int days);

/* TinyASR 端侧离线语音转文字（独立低优先级后台线程）。
 * 过程事件 CC_EV_ASR_PROGRESS：payload {"key","stage":"runtime"|"pack"|"transcribing","progress":0..1,"pack_label"?}；
 * 完成 CC_EV_DONE：payload {"key","text","lang"}；失败 CC_EV_FAILED。 */
enum { CC_EV_ASR_PROGRESS = 126 };
typedef int (*cc_asr_pcm_fn)(void *user, const char *path, float **out_pcm, size_t *out_frames);
void cc_asr_set_pcm_decoder(cc_core *core, cc_asr_pcm_fn fn, void *user);
cc_req cc_asr_transcribe(cc_core *core, const char *key, const char *audio_path, const char *ui_lang);
bool cc_asr_cached_get(cc_core *core, const char *key, char *buf, size_t cap);

#ifdef __cplusplus
}
#endif
