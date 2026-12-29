/* bridge：会话工具（022 T035 界面）——投票、会话内搜索、翻译、链接预览、清空聊天记录。规则与 JSON 合同见 chatly_core.h 的
 * “会话工具”一节与 core/src/chat_tools.h。
 *
 * - 数据来源：bridge_source.tools（真实核心 bridge_tool_core_ops，假核心 fake_tools.c）；为 NULL 时这些入口不显示。
 * - 每个命令一个请求号，结果经 bridge_tools_take_result 取；读类的结果直接进缓存视图（投票按 poll_id、搜索、译文按消息、
 *   链接预览按 url），界面每帧读视图即可。视图里的字符串都是固定缓冲区拷贝，只在 bridge_sync / bridge_on_event 里变。
 * - 投票：显示时加载一次、操作后刷新；核心推 CC_EV_POLL_UPDATE（实时更新）时直接用事件里的最新结果更新缓存，
 *   没带结果（拉取失败）时对已缓存的投票重新加载。
 * - 换账号 / 退出（bridge_account_reset）：全部缓存、在途记录与没取走的结果都丢掉。
 * 只在界面线程调用。 */
#ifndef CHATLY_BRIDGE_TOOLS_H
#define CHATLY_BRIDGE_TOOLS_H

#include "bridge.h"

struct bridge_tool_ops {
    cc_req (*poll_create)(void *core, const char *room_id, const char *question, const char *const *options, size_t n, bool multiple);
    cc_req (*poll_load)(void *core, const char *poll_id);
    cc_req (*poll_vote)(void *core, const char *poll_id, const char *const *option_ids, size_t n);
    cc_req (*poll_unvote)(void *core, const char *poll_id);
    cc_req (*poll_close)(void *core, const char *poll_id);
    cc_req (*msg_search)(void *core, const char *room_id, const char *query, const char *message_type, int offset, int limit);
    cc_req (*translate_status)(void *core);
    cc_req (*translate_text)(void *core, const char *text, const char *source, const char *target, const char *room_id,
                             const char *message_id, bool refresh);
    cc_req (*room_translation_set)(void *core, const char *room_id, int mode, const char *peer_lang);
    cc_req (*link_preview)(void *core, const char *url);
    cc_req (*chat_clear)(void *core, const char *room_id);
    int (*user_settings_get)(void *core, char *buf, size_t cap);   /* cc_user_settings_get：只读 link_preview_enabled */
    cc_req (*send_text_preview)(void *core, const char *room_id, const char *text, const char *token);   /* 带预览令牌发文字 */
    /* 发送前翻译权益（cc_entitlements_get）：返回 CC_SEND_TR_*，默认语言对写入 src / tgt（各至少 4 字节；服务端没给时 zh → es） */
    int (*send_translation)(void *core, char *src, char *tgt);
    cc_req (*translate_text_ctx)(void *core, const char *text, const char *source, const char *target,
                                 const char *room_id, const char *message_id, bool refresh, const char *context_json);
};
extern const bridge_tool_ops bridge_tool_core_ops;

bool bridge_tools_supported(const bridge *b);

/* ---- 投票 ---- */
#define BRIDGE_POLL_OPTS_MAX 12
#define BRIDGE_POLL_Q_MAX 500        /* 问题字符数（去首尾空白后） */
#define BRIDGE_POLL_OPT_MAX 200      /* 每个选项字符数 */
typedef struct {
    char id[64];
    char label[BRIDGE_POLL_OPT_MAX * 4 + 1];
    int votes;
    bool mine;                       /* 本人选了它 */
} vm_poll_opt;
typedef struct {
    int state;                       /* VM_LOAD_*；NONE 还没取 */
    char id[96];
    char question[BRIDGE_POLL_Q_MAX * 4 + 1];
    bool multiple, closed, creator_me;
    int total;                       /* 总票数（多选为人次） */
    int nopt;
    vm_poll_opt opts[BRIDGE_POLL_OPTS_MAX];
    int nmine;                       /* 本人选了几项 */
} vm_poll;
/* 取投票（缓存）：没取过时请求加载并返回 LOADING 的占位；失败后不自动重试（界面点“重试”调 bridge_poll_reload）。不会返回 NULL（来源不支持
 * 或 id 为空时 state 恒为 FAILED） */
const vm_poll *bridge_poll(bridge *b, const char *poll_id);
void bridge_poll_reload(bridge *b, const char *poll_id);
/* 本人能否在当前群发起投票（群设置 can_create_polls；群资料没加载时为 false 并请求加载） */
bool bridge_poll_can_create(bridge *b);
/* 命令：不受理（来源不支持、参数不合法、同一投票已有命令在途、已结束）返回 false。创建：问题与选项去首尾空白后核对长度，
 * 空白选项不受理（界面先剔除）；成功后结果带 message_id */
bool bridge_poll_create(bridge *b, const char *question, const char *const *options, int n, bool multiple);
bool bridge_poll_vote(bridge *b, const char *poll_id, const char *const *option_ids, int n);
bool bridge_poll_unvote(bridge *b, const char *poll_id);
bool bridge_poll_close(bridge *b, const char *poll_id);
bool bridge_poll_busy(const bridge *b, const char *poll_id);
bool bridge_poll_create_busy(const bridge *b);
/* 创建表单的校验：返回 true 时 question / options 可提交；n_valid 为有效选项数（去空白后非空） */
bool bridge_poll_form_ok(const char *question, const char *const *options, int n, int *n_valid);

/* ---- 会话内搜索（当前会话；E2EE / 仅转发时 unavailable） ---- */
#define BRIDGE_SEARCH_Q_MAX 200      /* 字节（去首尾空白后） */
#define BRIDGE_MSGSEARCH_PAGE 50
enum { VM_SEARCH_NONE_AVAILABLE = 0, VM_SEARCH_E2EE = 1, VM_SEARCH_RELAY_ONLY = 2 };
typedef struct {
    char id[96], sender_name[96], type[24];
    char room_id[96], room_name[96];   /* 所在会话（全局搜索用；会话内搜索也带） */
    char content[320];
    int64_t ts_ms;
} vm_msgsearch_item;
typedef struct {
    int state;                       /* VM_LOAD_*；NONE 还没搜过 */
    bool loading_more;
    char query[BRIDGE_SEARCH_Q_MAX + 1];
    int unavailable;                 /* VM_SEARCH_* */
    const vm_msgsearch_item *items;
    int count;
    bool has_more;
    int total;                       /* -1 不知道 */
    bool global;                     /* 最近一次是全局搜索（跨会话；不要求打开会话） */
} vm_msgsearch;
/* 搜索当前会话：去首尾空白后为空 / 超长返回 false（不截断）；新的搜索替换旧的（旧请求的结果作废） */
bool bridge_msgsearch(bridge *b, const char *query);
/* 搜索全部会话（022 T036 全局搜索）：规则同上，但不需要打开会话；与会话内搜索共用一份结果（互相替换） */
bool bridge_msgsearch_global(bridge *b, const char *query);
bool bridge_msgsearch_more(bridge *b);
void bridge_msgsearch_clear(bridge *b);
const vm_msgsearch *bridge_msgsearch_result(const bridge *b);

/* ---- 翻译 ---- */
enum { VM_TR_NONE = 0, VM_TR_LOADING, VM_TR_READY, VM_TR_FAILED, VM_TR_UNAVAILABLE, VM_TR_HIDDEN /* 用户收起了译文：不再自动翻译这条 */ };
typedef struct {
    int state;                       /* VM_TR_* */
    char text[1024];                 /* 译文（超长截在字符边界） */
    char target[8];
    int fail;                        /* FAILED：CC_FAIL_* */
} vm_translation;
/* 翻译一条消息的文字（译文显示在原文下方）；refresh 为 true 时要服务端重译。已在途返回 true 不重复提交。
 * target 为 NULL 时按界面语言（zh / en / es，其余按 en）。不受理返回 false */
bool bridge_translate_msg(bridge *b, const char *msg_id, const char *text, const char *target, bool refresh);
const vm_translation *bridge_translation(const bridge *b, const char *msg_id);   /* NULL 没有（收起的也是 NULL） */
void bridge_translation_drop(bridge *b, const char *msg_id);                       /* 收起译文 */
/* 翻译服务是否可用：-1 还没问 / 在问，0 不可用，1 可用；首次调用时请求 */
int bridge_translate_available(bridge *b);
/* 接收自动翻译：当前会话的模式为开（1），或跟随账号（0）而账号设置 translate_receive_auto 为开时，bridge_sync 里对
 * 可视区（由 bridge_translate_auto_range 上报）及最近 BRIDGE_AUTO_TR_RECENT 条对方发来的可翻译文字自动翻译
 * （跳过纯 URL、邮箱、纯数字/表情、字母数字混杂单串账号口令；按并发上限分批提交；失败不重试、不提示，收起的不再翻）。 */
#define BRIDGE_AUTO_TR_RECENT 6
void bridge_translate_auto_range(bridge *b, int first_idx, int last_idx);
bool bridge_auto_translatable_text(const char *text);
/* 会话的接收自动翻译：mode 0 跟随账号、1 开、2 关；peer_lang 为 NULL 时沿用当前值 */
bool bridge_room_translation_set(bridge *b, int mode);

/* ---- 发送前翻译（014 msg.send_translation / 019 FR-030） ----
 * 档位：OFF 没有入口（收藏夹恒为 OFF）；OPTIONAL 输入栏有开关；FORCED 锁定为开，翻译失败不发原文。可选档翻译失败也不发
 * （保留正文、提示重试，用户可关掉开关再发原文）。发送：先译成目标语言（源语言自动识别，目标取默认语言对的 target），再按账号设置
 * translate_keep_original 决定要不要带原文：开启时请求 content = 仅译文、original_text = 用户输入的原文（服务端只回给发送人自己，
 * 对方只看到译文；发送人的气泡里译文在上、原文在下）；关闭时只发译文。译文为空失败不发；与原文相同（不需要翻译）时只发原文、不带 original_text。
 * 不再把“译文\n\n原文”拼成一条正文（旧服务端不认识 original_text 时原文被忽略，这是可接受的过渡，不写拼接回退）。
 * 同一时刻只有一条在途。异步：结果经 bridge_tools_take_result（BTL_OP_SEND_TR，stx_kind 为 BRIDGE_STX_*）；OK 表示已交给核心发送 /
 * 编辑 / 转发（编辑的请求号在 submit_req，之后按 BRIDGE_OP_EDIT 的结果对上；转发的结果仍走 BRIDGE_OP_FORWARD）。 */
enum { BRIDGE_STX_TEXT = 1, BRIDGE_STX_FILES, BRIDGE_STX_EDIT, BRIDGE_STX_FORWARD, BRIDGE_STX_FILL };
typedef struct {
    int kind;                        /* BRIDGE_STX_*：文字 / 附件说明文字 / 编辑已发消息 / 转发附言 / 只翻译到输入框（不发） */
    const char *text;                /* 要翻译的正文（去首尾空白后 1..5000 字符） */
    const char *quote_id;            /* TEXT / FILES：引用的消息 */
    const char *link_url;            /* TEXT：输入栏预览成功的链接（译文里仍包含它才带预览令牌；有引用时不带） */
    const char *edit_id;             /* EDIT：被编辑的消息 */
    const char *const *paths;        /* FILES：附件路径（文件名与附件本身不翻译不改）、数量、是否发原图 */
    int npaths;
    bool image_original;
    const char *const *fwd_ids;      /* FORWARD：转发的消息（当前会话里的）、目标会话；语言对沿用默认语对（目前没有按目标会话取的来源） */
    int nfwd;
    const char *const *fwd_targets;
    int ntargets;
} bridge_send_tr_job;
int bridge_send_tr_tier(const bridge *b, char *src, char *tgt);   /* CC_SEND_TR_*；src / tgt 可为 NULL；来源不支持为 OFF */
/* 提交一次翻译作业；不受理（档位 OFF、已有一条在途、正文空或超过 5000 字符、参数不合法、来源不支持）返回 false */
bool bridge_send_tr_begin(bridge *b, const bridge_send_tr_job *job);
/* 翻译并发送当前会话的文字（text 须是去首尾空白后的正文）；quoted_id 非空时作为引用回复发出（BRIDGE_STX_TEXT 的简写） */
bool bridge_send_translated(bridge *b, const char *text, const char *quoted_id);
bool bridge_send_tr_busy(const bridge *b);
/* 这段正文需不需要翻译：去掉链接与 @提及（服务端翻译前会把它们换成占位符原样保留）后，没有文字（只剩链接、提及、数字、表情、标点）时为 false，
 * 界面直接发原文（不请求翻译，翻译服务不可用时也不被拦住）。拿不准按需要 */
bool bridge_send_tr_needed(const char *text);
/* 两段文字是否大体相同（“译到输入框”后用户小改还是重写；去首尾空白后公共前缀 + 公共后缀占较长一方的一半以上）。空串为 false */
bool bridge_text_mostly_same(const char *a, const char *b);
bool bridge_send_tr_keep(const bridge *b);   /* 账号设置 translate_keep_original（没取到按开） */
/* 组合规则（malloc）：*content 是要发的正文，*orig_out 是要随请求带的 original_text（没有为 NULL） */
bool bridge_send_tr_split(const char *original, const char *translated, bool keep_original, char **content, char **orig_out);
/* BRIDGE_STX_FILL 的译文（malloc，取走后清空）：没有（不需要翻译、与原文相同）为 NULL */
char *bridge_send_tr_take_filled(bridge *b);
/* 当前会话发文字：带不带预览令牌与译前原文由参数决定（见 bridge_send_text_preview 的条件）；original 可为 NULL */
bool bridge_send_text_full(bridge *b, const char *text, const char *quoted_id, const char *url, const char *original);
/* 能不能翻译：文字消息，或带说明文字的图片 / 文件 / 视频（取说明文字部分）；语音、贴纸等没有文字的不能 */
bool bridge_msg_translatable(const vm_msg *m);

/* ---- 链接预览 ---- */
enum { VM_LP_NONE = 0, VM_LP_LOADING, VM_LP_OK, VM_LP_NONE_FOUND /* no_preview / failed / blocked / unsupported */ };
typedef struct {
    int state;                       /* VM_LP_* */
    char url[512], title[160], description[240], site[64], token[160];
} vm_link_preview;
/* 正文里第一个 http / https 链接（找不到返回 false）：写入 out（放不下的截在字符边界，超过 2048 字节的不算链接） */
bool bridge_first_url(const char *text, char *out, size_t cap);
/* 解析链接预览（缓存，同一 url 只请求一次；设置 link_preview_enabled 关时不解析，返回 NULL）。NULL 表示没有可显示的 */
const vm_link_preview *bridge_link_preview(bridge *b, const char *url);
/* 发送带预览令牌的文字（url 对应的预览已 OK 且正文仍包含该链接时带上令牌）；不受理返回 false */
bool bridge_send_text_preview(bridge *b, const char *text, const char *url);

/* ---- 清空聊天记录（当前会话） ---- */
/* 能否清空：私聊任一方；群聊仅群主；没有会话 / 来源不支持为 false */
bool bridge_can_clear_chat(bridge *b);
bool bridge_clear_chat(bridge *b);
bool bridge_clear_busy(const bridge *b);

/* ---- 结果 ---- */
enum { BTL_OP_POLL_CREATE = 1, BTL_OP_POLL_VOTE, BTL_OP_POLL_UNVOTE, BTL_OP_POLL_CLOSE, BTL_OP_CLEAR, BTL_OP_ROOM_TR,
       BTL_OP_SEARCH, BTL_OP_TRANSLATE, BTL_OP_SEND_TR };
typedef struct {
    int op;                          /* BTL_OP_* */
    cc_req req;
    int status;                      /* BRIDGE_RES_OK / FAILED / CANCELLED */
    int fail, http_status, code;
    char server_message[256];
    bool uncertain;                  /* 结果不确定（断线、超时） */
    char key[257];                   /* poll_id / room_id / message_id */
    char message_id[96];             /* 创建投票：新消息 id */
    int deleted_count;               /* 清空：删了多少条 */
    int stx_kind;                    /* BTL_OP_SEND_TR：BRIDGE_STX_* */
    cc_req submit_req;               /* BTL_OP_SEND_TR + EDIT：随后提交的编辑请求号（结果按 BRIDGE_OP_EDIT 对上） */
    bool submit_failed;              /* BTL_OP_SEND_TR：翻译成功了，但核心没受理发送 / 编辑 / 转发 / 附件（上传记录满等） */
    bool filled;                     /* BTL_OP_SEND_TR + FILL：有译文可取（bridge_send_tr_take_filled） */
} bridge_tool_result;
bool bridge_tools_take_result(bridge *b, bridge_tool_result *out);
/* 结果 → 提示文案；不需要提示（成功、取消）写空串并返回 false */
bool bridge_tool_notice(const bridge_tool_result *r, char *out, size_t cap);

#endif
