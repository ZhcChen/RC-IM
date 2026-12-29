/* 应用路由与登录状态机（022 T020 / T021），纯 C、不依赖 CUI，ui_tests 直接测试。
 *
 * 页面：登录（账号密码）、扫码登录、注册、主界面、强制升级（盖住其余一切）。会话结束（核心 CC_EV_SESSION_ENDED、
 * 实时连接被服务端终止（1008 / 403 / 刷新后仍 401 / 用户不符）、退出登录）回登录页并带原因提示（只用本地文案）。
 * 每帧 router_frame：推进后端时钟 → 取空事件队列（登录结果、会话结束、需要升级、扫码、更新、诊断）→ 按会话状态换页。
 * 规则对照 desktop-macos MacAuthFormModel / MacAuthFailure / AgreementConsentState：
 *   - 启动预填最近登录的账号；上次没有明确取消“记住密码”且保存了密码时带出密码并直接显示账号密码页，否则默认扫码页；
 *   - 登录成功：记录历史账号；勾选记住密码则保存本次密码，否则删掉该账号保存过的密码；内存里的密码随即清零；
 *   - 提交前本地校验（账号、密码、注册时确认密码与昵称长度）；未勾选协议时弹“请先同意用户协议”；
 *     注册必须本次运行从服务端加载到已配置的协议；
 *   - 失败分类：账号或密码错误、网络（带网络诊断入口）、需要升级、封禁、账号已删除、账号已被注册、注册结果不确定、其他。
 * be 为 NULL 时是演示模式：直接停在主界面（无头截图的既有场景与离线演示用）。只在界面线程调用。 */
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "backend.h"
#include "i18n/i18n.h"

typedef enum { RT_LOGIN, RT_QR, RT_REGISTER, RT_MAIN, RT_UPGRADE } rt_route;

typedef enum {
    RF_NONE,
    RF_CREDENTIALS,     /* 账号或密码错误 */
    RF_NETWORK,         /* 断网、超时：带网络诊断入口 */
    RF_UPGRADE,         /* 需要升级（同时进入强制升级页） */
    RF_BANNED,          /* 账号被封禁（40301） */
    RF_DELETED,         /* 账号已删除（40410） */
    RF_ALREADY,         /* 注册：账号已被使用（40901 / 409） */
    RF_REG_UNCERTAIN,   /* 注册请求发出后断网或超时：账号可能已建好 */
    RF_AGREEMENT,       /* 注册：用户协议当前不可用 */
    RF_OTHER,           /* 其他：fail_msg 为服务端说明（没有时用通用文案） */
} rt_fail;

enum { RT_FIELD_ACCOUNT, RT_FIELD_NICKNAME, RT_FIELD_PASSWORD, RT_FIELD_CONFIRM, RT_FIELD_COUNT };
enum { RT_AGR_NONE, RT_AGR_LOADING, RT_AGR_READY, RT_AGR_FAILED };
enum { RT_DIAG_IDLE, RT_DIAG_RUNNING, RT_DIAG_OK, RT_DIAG_FAIL };
/* 会话结束原因：CC_SESSION_*（1..3），以及界面自己判定的 */
enum { RT_END_KICKED = CC_SESSION_KICKED /* 实时连接被服务端终止（1008 / 403 / 刷新后仍 401 / 用户不符）：在别处下线、设备被撤销 */ };

#define RT_PASSWORD_MAX 1025
#define RT_NICKNAME_MAX_CHARS 50  /* 同 Flutter / iOS AuthEntryModel.maxNicknameLength */
#define RT_PASSWORD_MIN_CHARS 6   /* 注册：同 AuthEntryModel.minPasswordLength */

typedef struct router {
    app_backend be;
    bool demo;                 /* 没有后端：固定主界面 */
    rt_route route;
    bool upgrade;              /* 强制升级（盖住其余页面） */
    uint64_t route_gen;        /* 每次换页加一（页面据此复位焦点、滚动） */
    double now, next_deadline;
    /* ---- 表单 ---- */
    char account[128];
    char password[RT_PASSWORD_MAX];
    char confirm[RT_PASSWORD_MAX];
    char nickname[256];
    char account_before_register[128];
    bool remember;             /* “记住密码”勾选 */
    bool agreed, agree_touched;
    int field_err[RT_FIELD_COUNT]; /* ui_msg_id；-1 没有 */
    rt_fail fail;
    char fail_msg[256];        /* 服务端说明（payload 带业务码时才有；核心的内部诊断不进这里） */
    bool submitting;
    cc_req pending;
    bool pending_register;
    char pending_account[128];
    bool terms_prompt;         /* 未勾选协议就提交：弹“请先同意用户协议” */
    /* ---- 用户协议 ---- */
    int agreement;             /* RT_AGR_* */
    cc_req agreement_req;
    bool agreement_configured, agreement_updated;
    char agreement_fp[72];
    /* ---- 会话 ---- */
    bool logged_in;
    uint64_t session_gen;
    char user_id[64];
    char self_name[256];
    bool signing_out;
    cc_req logout_req;
    int ended;                 /* CC_SESSION_* / RT_END_KICKED，0 没有（不显示核心 message） */
    char ended_msg[256];       /* 会话结束时服务端给的说明（事件 payload 的 server_message），没有为空串 */
    /* ---- 历史账号 ---- */
    cc_remembered_account remembered[CC_REMEMBERED_MAX];
    int remembered_n;
    /* ---- 扫码 ---- */
    cc_qr_login_status qr;
    bool qr_active;
    bool qr_start_failed;      /* qr_start 失败：停在 FAILED，等用户点重试 */
    char qr_text[40];          /* 当前编码进矩阵的内容 */
    int qr_size;               /* 每边模块数；0 没有二维码 */
    uint8_t qr_modules[CC_QR_MATRIX_MAX];
    /* ---- 升级 ---- */
    char upd_version[64];
    char upd_notes[2048];
    int upd_last_result;       /* 最近一次 CC_EV_UPDATE_CHECKED 的 code；-1 没收到 */
    cc_req upd_check_req;      /* 界面发起的手动检查（设置 → 关于，022 T050）：收到同一 req 的结果前为非 0 */
    /* ---- 网络诊断 ---- */
    bool diag_open;
    int diag_state;            /* RT_DIAG_* */
    cc_req diag_req;
    int diag_status, diag_fail;
    double diag_ms;
    /* ---- 偏好 ---- */
    cc_app_prefs prefs;
    bool prefs_save_failed;    /* 偏好写回失败（已撤回）：界面提示后清掉 */
    bool quit;                 /* 用户在强制升级页点了退出 */
} router;

void router_init(router *r, const app_backend *be);
/* 每帧开头调用一次 */
void router_frame(router *r, double now);
/* 换登录页（RT_LOGIN / RT_QR / RT_REGISTER）；提交中或已登录时不换 */
void router_go(router *r, rt_route page);
/* 用户改了某个字段：清掉它的错误与失败提示 */
void router_edited(router *r, int field);
/* 提交登录或注册（按当前页）；返回是否已发出请求 */
bool router_submit(router *r);
void router_set_agreed(router *r, bool agreed);
/* 条款确认框点“同意并继续”：勾选后再次提交 */
void router_accept_terms(router *r);
void router_set_remember(router *r, bool remember);
void router_select_remembered(router *r, int index);
void router_forget_remembered(router *r, int index);
void router_logout(router *r);
void router_qr_refresh(router *r);
void router_qr_retry(router *r);
void router_update_download(router *r);
void router_update_check(router *r);
/* 取消进行中的下载（设置 → 关于；核心保留已下的部分，下次续传）；返回是否确实取消了什么 */
bool router_update_cancel(router *r);
void router_diag_open(router *r, bool open);
void router_diag_run(router *r);
/* 偏好：主题 CC_THEME_*、主色 id、语言标签（"" 跟随系统） */
void router_set_theme(router *r, int theme);
void router_set_accent(router *r, const char *accent);
void router_set_language(router *r, const char *tag);
/* 兑换成功且套餐 code 为 zh_customer（中文特供版套餐）时，把界面语言持久化为简体中文（zh-Hans），不论之前是否手动选过；
 * 西语固定版、其他套餐、失败、已是 zh-Hans 都不动。返回是否做了切换。 */
bool router_apply_redeem_language(router *r, bool ok, const char *plan_code);
/* 整体写入偏好（设置页，022 T050）：返回 0 或后端的错误码。失败时同其他偏好撤回并提示“保存失败，已恢复原设置”；
 * quiet_invalid 时参数不合法（CC_ERR_INVALID，后端未改动）不提示，由调用方显示字段错误（代理地址）。 */
int router_set_prefs(router *r, const cc_app_prefs *p, bool quiet_invalid);

/* 当前失败提示的标题与说明（已翻译；没有为 NULL） */
const char *router_fail_title(const router *r);
const char *router_fail_body(const router *r);
/* 会话结束提示（已翻译；没有为 NULL） */
const char *router_ended_text(const router *r);
/* 是否显示主界面 */
bool router_in_main(const router *r);
/* 失败分类（单测用）：payload 为 CC_EV_FAILED 的 JSON；msg 只收服务端说明（payload 带业务码、且不是核心补的
 * “HTTP <状态>”），其余写空串 */
rt_fail router_classify(const char *payload_json, int32_t code, bool registering, char *msg, size_t cap, const char *message);
/* 界面语言：版本策略（西语固定版恒为西语；回退语言按版本）→ 保存的偏好 → 系统首选语言。main 在创建核心前也用它
 * 定请求头语言（复核 M3）。 */
ui_lang router_resolve_lang(int edition, const char *saved, const char *const *sys, int nsys);
