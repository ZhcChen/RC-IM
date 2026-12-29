/* bridge 内部头：bridge*.c 共用的结构体、常量与跨文件内部函数（不对界面公开，界面只用 bridge.h）。
 * 文件划分：bridge.c 核心与快照（代号、bury、op 表、事件分发、通用格式化与结果提示）；
 * bridge_chat.c 草稿、时间线转换、撤回 / 删除 / 多选、编辑、引用；bridge_forward.c 转发；
 * bridge_attach.c 附件上传与下载；bridge_extras.c 回应、置顶、收藏、@所有人、已读详情、跳转；
 * bridge_profile.c 资料、群与角色、在线状态、共享媒体；bridge_friends.c 好友、申请、黑名单、二维码、举报（022 T040）；
 * bridge_groups.c 群管理（022 T041）。 */
#ifndef CHATLY_BRIDGE_INTERNAL_H
#define CHATLY_BRIDGE_INTERNAL_H

#include "bridge.h"
#include "bridge_usersettings.h"
#include "bridge_account.h"
#include "fake/jsonl.h"
#include "i18n/i18n.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define CC_DB_ID_MAX_UI 256 /* 同核心 room_id / 消息 id 上限 */

typedef struct {
    vm_chat *rows;
    int count;
} chat_store;

typedef struct {
    vm_msg *msgs;
    int count;
} msg_store;

#define BRIDGE_OPS_MAX 32
enum { OP_LIST = 1, OP_OLDER = 2, OP_NEWER = 3, OP_RECALL = 4, OP_HIDE = 5, OP_CHAT_DEL = 6, OP_EDIT = 7,
       /* 022 T025 / T031 */
       OP_GROUP = 8, OP_PROFILE = 9, OP_MEDIA = 10, OP_REACT = 11, OP_PIN = 12, OP_FAV = 13, OP_FAVS = 14, OP_READS = 15, OP_JUMP = 16,
       OP_RXLOAD = 17 /* 历史消息回应的惰性加载（T031 独立复核 M1） */,
       OP_FOLDER = 18 /* 自定义分组命令（bridge_folders.c） */ };
#define RX_QUEUE_MAX 32
#define RX_INFLIGHT_MAX 3
#define RX_GAP 0.15          /* 两次惰性加载之间至少隔多久（秒） */
#define GRP_RETRY_MIN 2.0    /* 群资料加载失败后的重试退避（秒，翻倍到 GRP_RETRY_MAX；复核 M2） */
#define GRP_RETRY_MAX 60.0
#define BRIDGE_RESULTS_MAX 8
#define FWD_BATCHES_MAX 4    /* 同时在途的转发批次（022 T030） */
#define QUOTE_REQS_MAX 16    /* 记着的在途引用回复 */
#define UPLOADS_MAX 16       /* 记着的在途上传（022 T032） */
#define BRIDGE_SEL_MAX CC_MSG_DELETE_MAX

struct bridge {
    bridge_source src;
    uint64_t views_gen;             /* 上次看到的 views 代号 */
    bool synced;                    /* 至少比过一次（首帧必取） */
    const cc_chat_list_view *list_view;
    uint64_t list_gen;
    const cc_timeline_view *tl_view;
    uint64_t tl_gen;
    uint64_t tl_rev;                /* 消息 VM 重建次数（vm_timeline.rev：界面按它缓存行高） */
    char room[CC_DB_ID_MAX_UI + 1]; /* 当前会话（核心允许 room_id 最长 256 字节） */
    chat_store chats;
    msg_store msgs;
    vm_chat_list list_vm;
    vm_timeline tl_vm;
    /* 延迟释放（T031 独立复核 H1）：页面在构建阶段拿到的指针要到帧末绘制时才用（canvas 数据只拷指针），所以换会话、
     * 重建视图模型时替换下来的快照、JSON 文档与数组一律先“退役”，到下一次 bridge_sync 开头（上一帧已画完）或销毁时再释放 */
    struct { int kind; void *p; } *graves;
    int ngraves, gcap;
    char tail_id[CC_DB_ID_MAX_UI + 1]; /* 当前时间线末条 id（判断是否来了新消息） */
    bool tail_changed;
    bool tl_arrived;                /* 本帧当前会话的时间线从空变为有消息（打开时还没加载） */
    double next_deadline;
    /* 上次转给来源的已读条件（变了才再转） */
    bool rd_sent, rd_active, rd_visible, rd_latest;
    uint64_t rd_gen;
    char rd_room[CC_DB_ID_MAX_UI + 1];
    char rd_vis_id[CC_DB_ID_MAX_UI + 1];
    bool rd_context;
    bool blocked;                   /* 正在退出登录：不再转发改动类命令（T020/T021 复核 M4） */
    bool stale_text;                /* 界面语言变了：下一次 bridge_sync 按新语言重建视图模型（复核 L5） */
    /* 022 T022/T023 */
    int appended;                   /* 本帧接在原末条之后、别人发的新消息条数 */
    bool tail_mine;
    struct { cc_req req; int kind; int total; bool leave; char room[CC_DB_ID_MAX_UI + 1]; char **ids; int nids; } ops[BRIDGE_OPS_MAX]; /* bridge 提交、还没有结果的命令 */
    int nops;
    cc_req older_req;               /* 在途的向前翻页 */
    bool older_failed;
    cc_req newer_req;               /* 在途的向后翻页（定位窗口） */
    bool newer_failed;
    bool tl_ready, tl_became_ready; /* 时间线可定落点（复核 H1） */
    int incoming;                   /* 定位窗口外的新消息条数（复核 M4） */
    bool sent_pending;              /* bridge_send_text 之后、末条还没变成自己那条（复核 L1） */
    bool peer_dirty;                /* 对方已读水位前进：下一次 bridge_sync 重算双勾（复核 L7） */
    struct { char room[CC_DB_ID_MAX_UI + 1]; int mode; } muted_from[32]; /* 静音前的通知档位（复核 L3） */
    int nmuted_from;
    int notices[8];
    int nnotice;
    /* 022 T030：草稿以核心为准（cc_draft_*，列表摘要来自快照）；这里只放一条防抖中的待写入（到点、换会话、销毁时写） */
    struct { bool on; uint64_t epoch; char room[CC_DB_ID_MAX_UI + 1]; char *text; double due; } dpend;
    int draft_writes;               /* 实际转给来源的写入次数（单测观察防抖） */
    double now;                     /* 上一次 bridge_sync 的时间 */
    struct { int result; int max; bool unsupported; } fold;   /* 自定义分组命令：在途请求号、待取结果（1 成功 -1 失败）、max_folders */
    jl_doc *folders_doc;            /* 自定义分组原文（vm_folder 的字符串指向它） */
    /* 022 T030：多选（只属于当前会话）与撤回 / 删除结果 */
    bool sel_on;
    char **sel;
    int nsel;
    bridge_op_result results[BRIDGE_RESULTS_MAX];
    int nresults;
    vm_folder *folders;
    const char **folder_ids;
    /* 022 T025：群资料加载（角色 UNKNOWN 时）、资料面板、在线状态轮询、共享媒体 */
    struct { char room[CC_DB_ID_MAX_UI + 1]; cc_req req; bool failed; double retry_at, backoff; } grp;
    /* 历史消息回应的惰性加载（复核 M1）：本会话已请求过的 id、待请求队列、在途数与下一次可请求的时间 */
    char **rx_seen;
    int rx_nseen, rx_cap;
    char *rx_queue[RX_QUEUE_MAX];
    int rx_nq, rx_inflight;
    double rx_next_at;
    cc_req prof_req;                /* 在途的用户资料加载（私聊） */
    bool prof_failed, prof_dirty, list_dirty;
    char prof_room[CC_DB_ID_MAX_UI + 1];
    jl_doc *prof_doc, *mem_doc;
    vm_member *members;
    vm_profile prof;
    /* 024：气泡 @名字 → 成员的解析缓存（bridge_mention_resolve；换会话清空）。found 为假的负结果到 until 前不重查 */
    struct { bool used, found; double until; char msg[80], tok[64]; vm_mention_who who; } mn_cache[32];
    int mn_next;
    double pres_room_at, pres_list_at; /* 上次查在线状态的时间（打开的私聊 30 s、列表 60 s）；< 0 没查过 */
    char pres_room[CC_DB_ID_MAX_UI + 1];
    struct {
        vm_media vm;
        vm_media_item *items;
        char (*subs)[192];
        jl_doc **pages;
        int n, cap, npages;
        char *cursor;
        cc_req req;
    } media[VM_MEDIA_TABS];
    /* 022 T031：置顶列表、已读详情、收藏列表 */
    bool pins_dirty;
    jl_doc *pins_doc;
    vm_pin *pins;
    vm_pins pins_vm;
    jl_doc *reads_doc, *reads_mem_doc;
    vm_reader *readers;
    vm_member *unread;
    vm_reads reads;
    cc_req reads_req;
    jl_doc **fav_pages;
    int fav_npages;
    vm_fav *favs;
    int fav_n, fav_cap, fav_next;
    cc_req fav_req;
    vm_favs favs_vm;
    /* 022 T030：转发批次（不进 ops 表）。各目标并行、目标内串行：每个目标同一时刻只有一个请求在途，上一条确认发出后
     * 才提交下一条（先转发、最后附言）；一条失败该目标就停下（独立复核 中1）。全部目标结束后给一条结果 */
    struct {
        bool on, starting;
        int nt, pending;                          /* pending：还没结束的目标数 */
        int n;                                    /* 消息条数 */
        char **ids;                               /* 要转发的消息（副本） */
        char *note;                               /* 附言（已去首尾空白），没有为 NULL */
        char *note_orig;                          /* 发送前翻译：note 是译文时这里是译前原文，没有为 NULL */
        char *note_plain;                         /* 发送前翻译：不翻译的目标（收藏夹）发这个（原文），没有为 NULL */
        char from[CC_DB_ID_MAX_UI + 1];           /* 来源会话 */
        char room0[CC_DB_ID_MAX_UI + 1];          /* 第一个目标（单目标时界面跳过去） */
        char tgt[BRIDGE_FWD_TARGETS_MAX][CC_DB_ID_MAX_UI + 1];
        int next[BRIDGE_FWD_TARGETS_MAX];         /* 下一条的序号（n 为附言） */
        cc_req req[BRIDGE_FWD_TARGETS_MAX];       /* 在途的请求，没有为 0 */
        char lid[BRIDGE_FWD_TARGETS_MAX][CC_SEND_LOCAL_ID_LEN]; /* 在途请求的本地 ID（对 CC_EV_SEND_STATE） */
        bool unc_seen[BRIDGE_FWD_TARGETS_MAX];    /* 在途的这条进入过 UNCERTAIN */
        bool fin[BRIDGE_FWD_TARGETS_MAX];         /* 已结束 */
        bool hard[BRIDGE_FWD_TARGETS_MAX];        /* 确定失败 */
        bool unc[BRIDGE_FWD_TARGETS_MAX];         /* 结果不确定（可能已发出） */
        bool cnc[BRIDGE_FWD_TARGETS_MAX];         /* 被取消 / 丢弃 */
        int fail, http_status, code;
        char server_message[256];
    } fwd[FWD_BATCHES_MAX];
    /* 引用回复的请求号（服务端拒绝时提示原因；独立复核 低5） */
    cc_req qreq[QUOTE_REQS_MAX];
    int nqreq;
    int e2ee;   /* 运行模式 E2EE（当前会话按 send_check，否则来源 e2ee_active；每次 bridge_sync 取一次） */
    bool list_sync_failed;   /* 最近一次会话列表同步失败（CC_EV_CHATS_SYNCED code ≠ 0；FR-027 模式未知时给“重试”） */
    /* 022 T032：在途上传（按本地 ID；请求号取自提交与进度事件）与下载（按会话 + 附件 key） */
    struct { bool on; char room[CC_DB_ID_MAX_UI + 1]; char lid[CC_SEND_LOCAL_ID_LEN]; cc_req req; int64_t done, total; uint64_t seq;
             char names[BRIDGE_ATTACH_MAX][64]; int nnames; } up[UPLOADS_MAX];   /* names：提交时各文件的文件名（本地规则拒绝时指出哪一个） */
    struct { bool on; char room[CC_DB_ID_MAX_UI + 1]; char key[257]; cc_req req; int then; bool is_image; uint64_t seq; bridge_dl st; } dl[BRIDGE_DL_MAX];
    uint64_t att_seq;
    struct { bool on, found; char room[CC_DB_ID_MAX_UI + 1]; char key[257]; char path[1100]; time_t at, seen; uint64_t seq; } adl[256];   /* 自动下载路径查询缓存（022 T050） */
    uint64_t adl_seq;
    struct br_tools *tl;     /* 022 T035：投票、搜索、翻译、链接预览、清空（bridge_tools.c，第一次用到时分配） */
    struct br_friends *fr;   /* 022 T040：好友、申请、黑名单、二维码、举报（bridge_friends.c，第一次用到时分配） */
    struct br_groups *gr;    /* 022 T041：群管理（bridge_groups.c，第一次用到时分配） */
    int pao;                 /* 后台开关 group_member_profile_admin_only：1 开（其余按关）；pao_dirty 时下一次 sync 重读 */
    bool pao_dirty;
    struct br_names *names;  /* 群成员占位名（“用户 <ID 后 8 位>”）的字符串池，换账号时清空 */
    struct br_sub *sb;       /* 023：订阅与兑换（bridge_subscription.c，第一次用到时分配） */
    struct br_acct *ac;      /* 022 T050：账号页（bridge_account.c，第一次用到时分配） */
    struct br_us *us;        /* 022 T050：服务端用户设置（bridge_usersettings.c，第一次用到时分配） */
    /* 022 T034：最近使用的表情与贴纸（按账号；首次用到时从来源读，账号重置时清空）与在途的贴纸发送 */
    struct br_emoji *emoji;
    struct br_stkpk *stkpk;   /* 022 T034：贴纸包（bridge_stkpack.c） */
    struct br_storage *storage;   /* 022 T050：缓存占用（bridge_storage.c） */
    struct br_asr *asr;       /* TinyASR 离线语音转文字（bridge_asr.c） */
};

/* ---- 跨文件共用的宏与类型 ---- */
enum { GV_MEM, GV_DOC, GV_VIEW };   /* br_bury 的种类：malloc 内存、JSON 文档、快照 */
enum { GJ_PROFILE, GJ_GROUP, GJ_MEMBERS, GJ_PINNED };

/* ---- 跨文件共用的内部函数 ---- */
void br_format_hhmm(int64_t ms, char *out, size_t cap);
int br_av_from_id(const char *id);
bool br_same_str(const char *a, const char *b);
bool br_nz(const char *s);
/* 通用文字发送（bridge_chat.c）：quoted_id / preview_token / original_text 可为 NULL；有引用时登记请求号（失败给原因）。
 * 来源没有 send_text_ex 时只在没有 original_text 时退回 send_quoted / send_text（带预览令牌的拒绝）。lid 可为 NULL */
bool br_send_text_ex(bridge *b, const char *text, const char *quoted_id, const char *preview_token, const char *original_text);
void br_self_of(const bridge *b, const char **id, const char **name);
int br_dpend_write(bridge *b);
const vm_msg *br_msg_by_id(const bridge *b, const char *id);
void br_sel_remove(bridge *b, const char *id);
void br_sel_clear(bridge *b);
void br_msgs_free(msg_store *s);
int64_t br_now_ms_of(const bridge *b);
void br_rebuild_msgs(bridge *b);
bool br_view_ready(const cc_timeline_view *v);
const char *br_tail_id_of(const bridge *b);
void br_bury(bridge *b, int kind, const void *p);
void br_track_ids(bridge *b, cc_req req, int kind, const char *room, int total, bool leave, const char *const *ids, int nids);
void br_track_ex(bridge *b, cc_req req, int kind, const char *room, int total, bool leave);
void br_track(bridge *b, cc_req req, int kind);
void br_folder_on_result(bridge *b, const cc_event *ev);   /* OP_FOLDER 的结果（bridge_folders.c） */
int br_payload_fail(const char *json);
void br_copy_utf8(char *out, size_t cap, const char *s);
void br_ph_apply(const char *s, char *out, size_t cap, bool strip);   /* 服务端中文附件占位：strip 去掉 / 否则本地化 */
void br_push_result(bridge *b, const bridge_op_result *r);
bool br_row_kind(const vm_msg *m);
const char *br_fail_reason(const bridge_op_result *r);
bool br_forward_notice(const bridge_op_result *r, char *out, size_t cap);
int64_t br_iso_to_ms(const char *s);
jl_doc *br_get_doc(const bridge *b, int what, const char *key);
const char *br_first_nz(const char *a, const char *b2, const char *c);
/* b、room：群成员显示名按后台开关处理（见 br_member_name） */
int br_parse_members(const bridge *b, const char *room, const jl_val *root, vm_member **out, bool exclude, const char *self,
                     const vm_reader *skip, int nskip);
void br_prof_free(bridge *b);
void br_media_reset(bridge *b);
void br_presence_poll(bridge *b, double now);
void br_media_page(bridge *b, int tab, const cc_event *ev);
bool br_server_msg(const vm_msg *m);
void br_rx_pump(bridge *b, double now);
void br_favs_free(bridge *b);
void br_room_extras_reset(bridge *b);
bool br_extras_on_result(bridge *b, int kind, const char *room, int total, bool leave, const cc_event *ev, char **ids, int nids);
void br_extras_on_change(bridge *b, const cc_event *ev);
bool br_quote_on_event(bridge *b, const cc_event *ev);
bool br_fwd_kind(int k);
void br_fwd_drop_all(bridge *b);
bool br_fail_uncertain(int fail, int status);
void br_fwd_on_state(bridge *b, const cc_event *ev);
bool br_fwd_on_event(bridge *b, const cc_event *ev);
void br_att_reset(bridge *b);
bool br_att_on_event(bridge *b, const cc_event *ev);
bool br_up_can_take(const bridge *b, const char *lid);
bool br_up_running(const bridge *b, const char *lid);   /* 这个本地 ID 有记录且请求在途 */
void br_up_track(bridge *b, const char *room, const char *lid, cc_req req);
bool br_upload_notice(const bridge_op_result *r, char *out, size_t cap);
bool br_download_notice(const bridge_op_result *r, char *out, size_t cap);
/* bridge_forward.c：UTF-8 解码一个码点、折叠后的码点序列（超出 cap 截断）、折叠后包含 */
uint32_t br_utf8_next(const unsigned char *s, int n, int *len);
void br_link_badge(const char *host, char *out, size_t cap);   /* 链接页签徽标（bridge_profile.c） */
int br_fold_str(const char *s, int n, uint32_t *out, int cap);
bool br_fold_contains(const char *hay, const uint32_t *q, int nq);
/* bridge_tools.c（022 T035） */
bool br_tools_on_event(bridge *b, const cc_event *ev);
void br_tools_reset(bridge *b);
void br_tools_sync(bridge *b);
void br_tools_free(bridge *b);
/* bridge_account.c（022 T050） */
bool br_acct_on_event(bridge *b, const cc_event *ev);
void br_acct_reset(bridge *b);
void br_acct_free(bridge *b);
/* bridge_subscription.c（023） */
bool br_sub_on_event(bridge *b, const cc_event *ev);
void br_sub_reset(bridge *b);
void br_sub_free(bridge *b);
/* bridge_usersettings.c（022 T050） */
bool br_us_on_event(bridge *b, const cc_event *ev);
void br_us_sync(bridge *b);
void br_us_reset(bridge *b);
void br_us_free(bridge *b);
/* bridge_friends.c（022 T040） */
bool br_friends_on_event(bridge *b, const cc_event *ev);
void br_friends_sync(bridge *b);
void br_friends_reset(bridge *b);
void br_friends_free(bridge *b);
/* bridge_groups.c（022 T041） */
void br_names_free(bridge *b);
/* 群成员显示名（见 bridge_groups.h bridge_member_display_name）；is_group：1 群、0 不是、-1 查会话列表 */
const char *br_member_name(const bridge *b, const char *room_id, int is_group, const char *user_id, const char *nickname,
                           const char *username, int target_role);
void br_pao_refresh(bridge *b);
bool br_groups_on_event(bridge *b, const cc_event *ev);
void br_groups_sync(bridge *b);
void br_groups_reset(bridge *b);
void br_groups_free(bridge *b);
/* 022 T034（bridge_stkpack.c） */
bool br_stkpk_on_event(bridge *b, const cc_event *ev);
void br_stkpk_reset(bridge *b);
void br_stkpk_free(bridge *b);
/* 022 T050（bridge_storage.c） */
bool br_storage_on_event(bridge *b, const cc_event *ev);
void br_storage_reset(bridge *b);
void br_storage_free(bridge *b);
bool br_asr_on_event(bridge *b, const cc_event *ev);
void br_asr_reset(bridge *b);
void br_asr_free(bridge *b);
/* 022 T034（bridge_emoji.c） */
void br_emoji_reset(bridge *b);
void br_emoji_free(bridge *b);
bool br_sticker_on_event(bridge *b, const cc_event *ev);
/* 重发贴纸待发行：先取出贴纸（不看发送状态，加密的不算），重发受理后登记请求号（T033/T034 复核 4） */
bool br_sticker_of_msg(const bridge *b, const vm_msg *m, bridge_sticker *out);
void br_sticker_retry_track(bridge *b, const bridge_sticker *st, cc_req r);

#endif
