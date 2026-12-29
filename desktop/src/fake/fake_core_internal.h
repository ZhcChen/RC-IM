/* 假核心内部头：fake_core*.c 共用的结构体与跨文件内部函数（测试与截图只用 fake_core.h）。
 * 文件划分：fake_core.c 字符串池、JSON 写出、快照、bridge_source 回调表、列表操作与事件、tick、测试开关、夹具解析；
 * fake_chat.c 发送 / 引用 / 转发、撤回与删除、编辑与草稿；fake_attach.c 附件上传与下载；
 * fake_extras.c 表情回应、置顶、收藏、已读详情、跳转；fake_profile.c 资料、在线状态、群资料、共享媒体；
 * fake_friends.c 好友、申请、黑名单、我的二维码、举报（022 T040）；fake_groups.c 群管理（022 T041）。 */
#ifndef CHATLY_FAKE_CORE_INTERNAL_H
#define CHATLY_FAKE_CORE_INTERNAL_H

#include "fake_core.h"
#include "bridge_friends.h"
#include "bridge_groups.h"
#include "bridge_tools.h"
#include "bridge_usersettings.h"
#include "bridge_account.h"
#include "bridge_subscription.h"
#include "jsonl.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

typedef struct pool_blk { struct pool_blk *next; void *pad; } pool_blk; /* 16 字节头，数据保持 malloc 对齐 */

typedef struct {
    const jl_val *node;    /* 夹具里的 message 对象；运行中新产生的为 NULL */
    const char *id, *sender_id, *sender_nickname, *content;
    const char *status;    /* 服务端状态原文：sent / read …，NULL 没有 */
    const char *created_at; /* 运行中生成的历史消息（夹具 history）的时间，夹具消息为 NULL（原样写回 DOM） */
    struct { const char *key; int n; bool self; } reacts[6];   /* 022 T031：表情回应（夹具 reactions，回应切换后改） */
    int nreact;
    /* 回应进了“核心缓存”：服务端历史不带回应（T031 独立复核 M1），夹具里的 reactions 是服务端的真值，只有 cc_reactions_load、
     * 本人切换或他端推送（fake_core_remote_react）之后才写进时间线快照 */
    bool rx_loaded;
    bool pinned;           /* 022 T031：已置顶（夹具 is_pinned） */
    int pin_seq;           /* 置顶先后（置顶列表按它倒序） */
    int fav;               /* 022 T031：收藏 1 / 0，-1 没有已知状态（夹具 favorited） */
    int fav_seq;
    const jl_val *reads;   /* 022 T031：夹具 reads（已读详情：readers、restricted、restricted_reason） */
    int delivery;          /* CC_DELIVERY_* */
    double status_at;      /* >0：到这个时间推进发送状态 */
    bool deleted, by_admin; /* 022 T030：撤回 / 删除状态（夹具 is_deleted / deleted_reason / recalled_by_admin，运行中可变） */
    int del_reason;
    bool edited;           /* 022 T030：已编辑（夹具 is_edited，编辑成功后置位） */
    bool will_fail;        /* 022 T030：发送状态推进时变成失败（fake_core_fail_delivery） */
    /* 022 T030 引用 / 转发：发送的请求号（状态推进到已发出 / 失败时推 DONE / FAILED）、失败种类与 HTTP 状态 */
    cc_req send_req;
    int fail_code, fail_status;
    int fail_api_code;        /* 业务码（0 写 null），复核低5：FAILED payload 带 kind / code / server_message */
    const char *fail_msg;     /* 服务端说明（NULL 写 null） */
    const char *fail_reason;  /* 022 T034：FAILED payload 的 reason（贴纸原图取不到；NULL 不写） */
    bool fail_sess;           /* 会话层已送出后被取消（核心 OUT_SESSION_SENT：先推 SEND_STATE 不确定，再以 CANCELLED 失败） */
    /* 022 T032：附件待发行的部件 JSON（原样写出）、本机文件（重发时再传）与是否原图 */
    const char *parts_raw;
    const char **up_paths;
    int up_n;
    bool up_original;
    const char *type_raw;  /* 运行中产生的消息的 message_type（转发图片 / 文件），NULL 为 text */
    const jl_val *parts;   /* 转发来的部件（来源夹具的 parts，原样写出） */
    const char *fwd_id, *fwd_room, *fwd_sender_id, *fwd_sender_nick;   /* forward_message */
    const char *q_id, *q_sender_id, *q_sender_nick, *q_type, *q_content; /* quoted_message（发送时的快照，删除状态写出时再查） */
    bridge_msg_extra ui;
    const char *orig;         /* 发送前翻译的译前原文（original_text，只有本人的消息有） */
    const char *lid;          /* 发送成功后换成服务端 id 时保留的本地 ID（fake_core_set_server_ids；同核心 cc_timeline_item.local_id） */
} fk_msg;

typedef struct {
    const char *id, *content, *type_raw, *sender_id, *sender_nickname, *created_at;
} fk_preview;

typedef struct {
    const jl_val *node;    /* 夹具里的 chat 对象 */
    const char *room_id, *friend_user_id;
    cc_room_type room_type;
    int unread;
    int mention_n;         /* 024：未读 @ 本人的消息数（夹具 chat.unread_mention_count；视口已读 / 标已读时按消息里的 mentioned_user_ids / mention_all 重算） */
    char mention_first[96]; /* 024：最早一条未读 @ 的消息 id（夹具 chat.first_unread_mention_message_id），空串没有 */
    bool muted, peer_deleted, typing;
    bool pinned, archived, marked_unread; /* 022 T022：列表操作在内存里模拟 */
    bool detached;         /* 定位窗口（has_more_after）：open_latest 后回到最新 */
    int hidden_after;      /* 定位窗口之后还没露出来的条数（向后翻页 / 回到最新再露出） */
    double newer_at, latest_at; /* >0：向后翻页 / 回到最新在这个时间完成 */
    cc_req newer_req, latest_req;
    int offline_n;         /* 夹具 ui.offline：末尾这几条是“离线期间到的”，打开时先给不含它们的缓存（复核 H1） */
    bool cached;           /* 正在显示本地缓存（source CACHE、STALE），server_at 时合并服务端页 */
    double server_at;
    int notify_mode;       /* CC_NOTIFY_* */
    int64_t muted_until_ms; /* 定时静音到期（墙钟毫秒），0 = 一直静音 / 没静音 */
    int translate_mode;    /* 022 T035：接收自动翻译 0 跟随 / 1 开 / 2 关（cc_room_translation_set） */
    char translate_peer[8];
    int64_t peer_until_us; /* 对方已读水位 */
    bool removed;          /* 022 T030：已删除聊天（不再出现在列表） */
    int role;              /* BRIDGE_ROLE_*（夹具 ui.role） */
    const char *owner_id;  /* 夹具 ui.owner_id */
    const char *peer_notice; /* 夹具 ui.peer_notice：对方操作记录提示（需 entitlements.peer_history） */
    bool peer_loaded;
    int start;             /* 时间线窗口从第几条开始（之前的是“更早还有”，向前翻页再露出来） */
    int32_t tl_error;      /* 最近一次翻页失败的码 */
    double older_at;       /* >0：向前翻页在这个时间完成 */
    cc_req older_req;
    bool has_last;
    fk_preview last;
    int fix_delivery;      /* 夹具 ui.last_status 为 pending / failed / uncertain：列表行的 last_delivery（新末条到来后清掉） */
    char *draft;           /* 022 T030：草稿全文（malloc），没有为 NULL；夹具 ui.draft 为初始值 */
    /* 022 T025 / T031 */
    int last_status_ui;    /* 夹具 ui.last_status 为 sent / read：列表行的 last_receipt（VM_ST_SENT / READ） */
    const char *pinned_preview; /* 夹具 ui.pinned_preview：没有置顶消息时合成一条置顶（id “pin-preview”） */
    bool pins_loaded, profile_loaded;
    /* 在线状态缓存：夹具 ui.presence_lazy 的会话第一次 cc_presence_query 后才有（推 PRESENCE）；其余会话只在
     * fake_core_set_presence 之后有，之前 cc_presence_get 返回“没有”，列表按夹具 ui.online / last_seen 显示 */
    bool presence_lazy, presence_known;
    bool group_loaded;     /* 夹具 ui.group_lazy：群资料要 cc_group_load 之后才有（之前角色 UNKNOWN） */
    const jl_val *members; /* 夹具 entry.members：[{user_id, username, nickname, role}] */
    const char *announcement;
    int last_seen_min;     /* 夹具 ui.last_seen_min：多少分钟前在线（在线状态 last_seen_ms），0 没有 */
    bridge_chat_extra ui;
    fk_msg *msgs;
    int n, cap;
    uint64_t tl_gen;
} fk_chat;

struct fake_core {
    jl_doc *doc;           /* 夹具 DOM：字符串直接引用它 */
    pool_blk *pool;
    fk_chat *chats;
    int nchat;
    int read_all_calls;   /* 全部已读调用次数（测试用） */
    int chat_cap;          /* 022 T041：多留几个空位给运行中新建 / 加入的群（不 realloc，fk_chat 指针保持有效） */
    jl_doc **xdocs;        /* 022 T041：运行中改写的会话 / 成员 JSON（字符串仍被旧指针引用，留到销毁） */
    int nxdocs;
    const char *self_id, *self_name, *self_username, *initial_room;
    int clock_start_min;
    double sent_after, read_after, reply_delay;
    const char *grp_sender_id, *grp_sender_name;
    int grp_sender_av;
    struct { const char *text, *tr; } replies[8];
    int nreplies, reply_idx;
    const jl_val *shared;  /* 夹具 shared：media_av（图片个数）、files（title / size） */
    /* 模拟时钟与自动回复 */
    double now;
    int reply_chat;        /* -1 没有 */
    double reply_at;
    char active[128];      /* 当前进入的会话（自动回复到别的会话时加未读） */
    int local_seq;
    /* 代号：每次改动递增，写进快照 */
    uint64_t counter, views_gen, list_gen;
    /* 022 T022 / T023 */
    bool auto_dates;
    int64_t today_ms;      /* 夹具 "today"：日期分隔的“今天”（0 取系统时间） */
    const char *folders_json;
    uint32_t list_flags;   /* 会话列表快照的 CC_VIEW_*（模拟同步中 / 缓存未确认） */
    int32_t list_error;
    int page;              /* 向前翻页每页条数 */
    double older_delay;
    int fail_ops, fail_older; /* 接下来几次列表操作 / 翻页失败 */
    int fail_send;         /* 接下来几次发送不受理 */
    double server_delay;   /* 缓存先显之后多久合并服务端页 */
    cc_req next_req;
    struct { cc_req req; int type; int32_t code; char msg[128]; char payload[8192]; } pend[32], out[32];
    int npend;
    cc_event evs[32];
    struct { int room_set, room_null; bool active, visible, context, latest; char room[128], vis[128]; int calls; } rd;
    struct { int kind; fk_chat *c; bool v; double at; cc_req req; bool old_pinned, old_archived, old_marked, old_muted; int old_unread, old_mode; int64_t old_until; }
        rollback[8];
    int nrollback;
    /* 022 T030：撤回 / 删除（op_delay 秒后完成并推事件）、权益、失败注入 */
    bool ent_view_recalled, ent_peer_history, relay_only;
    double op_delay;
    struct { cc_req req; int kind; int chat; const char **ids; int n; bool both, leave; double at; } mops[16];
    int nmops;
    int fail_mops, fail_kind, fail_apply;   /* 接下来几次失败、失败种类、失败前先生效几条 */
    int mop_calls;                           /* 撤回 / 删除命令调用次数 */
    /* 022 T030：编辑（op_delay 秒后完成）、草稿（账号代次）、发送失败注入 */
    struct { cc_req req; int chat; const char *id, *text, *orig; double at; } edits[8];
    int nedits;
    int edit_calls, cancel_calls;
    int fail_edits, fail_edit_kind, fail_edit_status, fail_edit_code;
    char fail_edit_msg[512];
    uint64_t draft_epoch;
    int draft_calls;
    char typing_log[16][96]; /* D14：界面对核心的输入状态调用记录："in:<room>:1|0" / "stop:<room>|*"（单测用） */
    int typing_nlog;
    int fail_deliver;
    /* 022 T030：转发失败注入（接下来几次转发在状态推进时失败）与调用计数 */
    int fail_fwd, fail_fwd_kind, fail_fwd_status;
    int fwd_calls, quote_calls, text_calls;
    int del_calls, del_both;   /* cc_chat_delete 调用次数与最近一次的 for_both */
    /* 复核中1：文字发送（含转发附言）失败注入；复核低2：E2EE 运行中 */
    int fail_txt, fail_txt_kind, fail_txt_status;
    int e2ee;
    /* FR-027：cc_send_check 结果（CC_SEND_OK / DENY_E2EE / DENY_MODE_UNKNOWN）；会话列表同步次数；同步时把模式未知变已知 */
    int send_ck, sync_calls;
    bool sync_fixes_mode;
    /* 022 T032：上传 / 下载模拟（进度每 0.1 秒一次，按 att_secs 走完）、失败注入、调用记录 */
    struct { bool on; char room[128]; char lid[64]; cc_req req; int64_t done, total; double next_at; bool fail;
             char reject[32]; int64_t limit; int index; } ups[24];   /* 比 bridge 的上传记录（16）多：单测要能把 bridge 填满 */
    struct { bool on; char room[128]; char key[257]; cc_req req; int64_t done, total; double next_at; bool fail; bool write; char path[1100]; } dls[8];
    double att_secs;
    int fail_up, fail_dl;
    char reject[32];
    int64_t reject_limit;
    int reject_index;
    int up_calls, dl_calls;
    struct { int n; bool original; char text[256], quoted[64], dest[1100], key[257]; } last_att;
    char dl_dir[512];
    /* 022 T025 / T031：延时完成的命令（群资料加载、回应、置顶、收藏），失败注入，调用计数 */
    struct { cc_req req; int kind; int chat; const char *id, *key; bool on; double at; } xops[16];
    int nxops;
    int fail_x, fail_x_kind, fail_x_status;
    int fail_grp;          /* 接下来几次群资料加载失败（T031 独立复核 M2） */
    int pin_seq, fav_seq;
    bool favs_loaded;
    int fav_page;          /* 夹具 fav_page：收藏列表每页最多几条（默认 50） */
    int x_calls[16];       /* 按 FX_* 计数 */
    struct fk_tools *tl;   /* 022 T035：会话工具（fake_tools.c；夹具有 "tools" 时才有） */
    struct fk_friends *fr; /* 022 T040：好友等（fake_friends.c；夹具有 "friends" 时才有） */
    struct fk_folders *fo; /* 自定义分组（fake_folders.c；始终存在） */
    struct fk_sub *sub;    /* 023：订阅与兑换（fake_subscription.c；夹具有 "subscription" 时才有） */
    struct fk_acct *ac;    /* 022 T050：账号页（fake_account.c；夹具有 "account" 时才有） */
    struct fk_us *us;      /* 022 T050：服务端用户设置（fake_usersettings.c；夹具有 "user_settings" 时才有） */
    struct fk_groups *gr;  /* 022 T041：群管理（fake_groups.c；夹具有 "groups" 时才有） */
    /* 022 T034：贴纸发送（调用计数、最近一次的附件 JSON、服务端拒绝注入）与账号级本机偏好（chat_state，内存） */
    int stk_calls;
    char last_stk[2048];
    int fail_stk, fail_stk_status, fail_stk_code;
    char fail_stk_msg[128];
    struct { char acct[64]; char key[64]; char *json; } cstate[8];
    int cstate_gets, cstate_sets;
    bool cstate_off;       /* 模拟没登录：get / set 都失败 */
    /* T033/T034 复核：发送成功后把 local-… 换成服务端 id（同真实核心，默认关：既有用例按本地 id 断言）；
     * 贴纸的 key / 缩略图 key 必须属于发送的会话、贴纸包必须已添加（owned_packs 为空时不校验包）；
     * chat_state 按账号（self_id）分开存，fake_core_set_self 模拟换账号 */
    bool server_ids;
    int srv_seq;
    char owned_packs[16][64];
    int nowned;
    /* 022 T034 贴纸包（fake_stkpack.c）：是否拉过服务端、各调用计数、失败注入、最近一次发送 */
    bool pk_loaded;
    int pk_load_calls, pk_avail_calls, pk_search_calls, pk_add_calls, pk_remove_calls, pk_send_calls;
    int pk_fail_load, pk_fail_cmd, pk_fail_avail;   /* 接下来 n 次失败 */
    int pk_send_fail;
    char pk_send_reason[32];
    char pk_last_search[260], pk_last_send[160];
    int stk_refused;       /* 按上面的校验被拒的次数 */
    /* 022 T050 缓存占用（fake_storage.c）：各类字节数（图片、下载、语音视频、贴纸、其他）、在途的清理、调用计数、失败注入 */
    uint64_t cache[5];
    struct { cc_req req; unsigned mask; double at; } cm_ops[4];
    int ncm, cm_calls[2], cm_fail;
    /* 自动下载好的附件（fake_storage.c）：房间 + key → 本机路径；清理“下载”或“语音视频”类别时清空 */
    struct { char room[64], key[128], path[512]; } adl[8];
    int nadl, adl_calls;
};

/* ---- 跨文件共用的宏与类型 ---- */
typedef struct { char *p; size_t n, cap; bool oom; } sb;
enum { FX_GROUP, FX_PROFILE, FX_PRESENCE, FX_MEDIA, FX_REACT, FX_REACT_LOAD, FX_PIN, FX_PINNED_LOAD, FX_FAV, FX_FAVS, FX_READS, FX_JUMP };

/* ---- 跨文件共用的内部函数 ---- */
void *fki_pool_alloc(fake_core *fk, size_t n);
const char *fki_pool_strdup(fake_core *fk, const char *s);
void fki_sb_putn(sb *b, const char *s, size_t n);
void fki_sb_put(sb *b, const char *s);
void fki_sb_qstr(sb *b, const char *s);
void fki_sb_key(sb *b, bool *any, const char *k);
void fki_kv_str(sb *b, bool *any, const char *k, const char *v);
void fki_kv_int(sb *b, bool *any, const char *k, long long v);
void fki_kv_bool(sb *b, bool *any, const char *k, bool v);
void fki_write_msg(sb *b, const fk_chat *c, const fk_msg *m);
fk_chat *fki_find_chat(fake_core *fk, const char *room);
fk_msg *fki_find_msg(fk_chat *c, const char *id);
void fki_touch_list(fake_core *fk);
void fki_touch_tl(fake_core *fk, fk_chat *c);
fk_msg *fki_push_new_msg(fake_core *fk, fk_chat *c);
void fki_set_last(fk_chat *c, const fk_msg *m, const char *sender_nickname);
cc_req fki_s_send_text(void *core, const char *room, const char *text);
void fki_tools_parse(fake_core *fk, const jl_val *root);
void fki_tools_free(fake_core *fk);
const bridge_tool_ops *fki_tool_ops(const fake_core *fk);
cc_req fki_s_retry(void *core, const char *room, const char *id);
cc_req fki_s_send_quoted(void *core, const char *room, const char *text, const char *quoted_id);
cc_req fki_s_send_text_lid(void *core, const char *room, const char *text, char *lid, size_t cap);
int fki_s_e2ee_active(void *core);
int fki_s_send_check(void *core, const char *room);
cc_req fki_s_send_forward(void *core, const char *room, const char *id, const char *from, char *lid, size_t cap);
cc_req fki_s_send_sticker(void *core, const char *room, const char *atts, const char *quoted_id, char *lid, size_t cap);
cc_req fki_send_sticker_impl(fake_core *fk, const char *room, const char *atts, const char *quoted_id, char *lid, size_t cap, bool pack);
/* 022 T034 贴纸包（fake_stkpack.c） */
cc_req fki_s_sp_load(void *core);
int fki_s_sp_get(void *core, char *buf, size_t cap);
cc_req fki_s_sp_available(void *core);
cc_req fki_s_sp_search(void *core, const char *keyword);
cc_req fki_s_sp_add(void *core, const char *pack_id);
cc_req fki_s_sp_remove(void *core, const char *pack_id);
bool fki_s_adl_path(void *core, const char *room, const char *key, const char *name, char *out, size_t cap);
cc_req fki_s_cache_stats(void *core);
cc_req fki_s_cache_clear(void *core, unsigned mask);
double fki_tick_storage(fake_core *fk, double now);
cc_req fki_s_send_pack_sticker(void *core, const char *room, const char *pack, const char *item, const char *quoted, char *lid, size_t cap);
int fki_s_chat_state_get(void *core, const char *key, char *buf, size_t cap);
int fki_s_chat_state_set(void *core, const char *key, const char *json);
cc_req fki_push_event_ex(fake_core *fk, cc_req req, int type, int32_t code, const char *msg, const char *payload);
cc_req fki_push_event(fake_core *fk, cc_req req, int type, const char *payload);
int64_t fki_s_now_ms(void *core);
int fki_s_deleted_kind(void *core, const cc_message *m);
cc_req fki_s_peer_events_load(void *core, const char *room);
int fki_s_peer_events_get(void *core, const char *room, char *buf, size_t cap);
cc_req fki_s_msg_recall(void *core, const char *room, const char *const *ids, size_t n);
cc_req fki_s_msg_hide(void *core, const char *room, const char *const *ids, size_t n);
cc_req fki_s_chat_delete(void *core, const char *room, bool for_both, bool leave_group);
double fki_tick_mops(fake_core *fk, double now);
int fki_s_edit_check(void *core, const cc_timeline_item *it);
const cc_timeline_item *fki_s_last_editable(void *core, const cc_timeline_view *v);
cc_req fki_s_msg_edit(void *core, const char *room, const char *id, const char *text, const char *original_text);
cc_req fki_s_send_text_ex(void *core, const char *room, const char *text, const char *quoted_id, const char *token, const char *original_text, char *lid, size_t cap);
double fki_tick_edits(fake_core *fk, double now);
bool fki_s_cancel(void *core, cc_req req);
int fki_s_draft_get(void *core, const char *room, char *buf, size_t cap, uint64_t *epoch);
int fki_s_draft_set(void *core, uint64_t epoch, const char *room, const char *text);
void fki_s_typing_input(void *core, const char *room, bool has_text);
void fki_s_typing_stop(void *core, const char *room);
int fki_s_typing_users(void *core, const char *room, size_t n, char *buf, size_t cap);
void fki_iso_from_ms(int64_t ms, char *out, size_t cap);
bool fki_up_restart(fake_core *fk, fk_chat *c, fk_msg *m, cc_req req);
cc_req fki_s_send_files(void *core, const char *room, const char *text, const char *quoted_id, const char *const *paths, size_t n, bool original, const char *original_text, char *lid, size_t cap);
cc_req fki_s_download(void *core, const char *room, const char *key, const char *name, uint64_t size, const char *dest);
bool fki_att_cancel(fake_core *fk, cc_req req);
double fki_tick_att(fake_core *fk, double now);
int fki_copy_out(sb *b, char *buf, size_t cap);
void fki_push_sb(fake_core *fk, cc_req req, int type, sb *b);
cc_req fki_queue_x(fake_core *fk, int kind, fk_chat *c, const char *id, const char *key, bool on);
cc_req fki_s_group_load(void *core, const char *room);
bool fki_s_group_role(void *core, const char *room, int *role, const char **owner_id);
int fki_s_group_member_role(void *core, const char *room, const char *uid);
int fki_s_group_info_get(void *core, const char *room, char *buf, size_t cap);
int fki_s_group_members_get(void *core, const char *room, size_t off, size_t lim, char *buf, size_t cap);
int fki_s_mention_all_allowed(void *core, const char *room);
int fki_s_pin_allowed(void *core, const char *room);
cc_req fki_s_user_profile_load(void *core, const char *uid);
int fki_s_user_profile_get(void *core, const char *uid, char *buf, size_t cap);
cc_req fki_s_presence_query(void *core, const char *const *ids, size_t n);
int fki_s_presence_get(void *core, const char *uid, cc_presence *out);
cc_req fki_s_room_media_load(void *core, const char *room, const char *kind, const char *before, int limit);
cc_req fki_s_reaction_toggle(void *core, const char *room, const char *id, const char *key);
cc_req fki_s_reactions_load(void *core, const char *room, const char *id);
cc_req fki_s_message_pin(void *core, const char *room, const char *id, bool on);
cc_req fki_s_pinned_load(void *core, const char *room);
int fki_s_pinned_get(void *core, const char *room, char *buf, size_t cap);
cc_req fki_s_message_favorite(void *core, const char *room, const char *id, bool on);
int fki_s_message_favorited(void *core, const char *id);
cc_req fki_s_favorites_load(void *core, int limit, int offset);
cc_req fki_s_read_details(void *core, const char *room, const char *id);
cc_req fki_s_jump(void *core, const char *room, const char *id);
double fki_tick_xops(fake_core *fk, double now);
void fki_friends_parse(fake_core *fk, const jl_val *root);
void fki_friends_free(fake_core *fk);
double fki_tick_friends(fake_core *fk, double now);
const bridge_friend_ops *fki_friend_ops(const fake_core *fk);
/* 自定义分组（fake_folders.c） */
void fki_folders_parse(fake_core *fk);
void fki_folders_free(fake_core *fk);
cc_req fki_s_folder_create(void *core, const char *json);
cc_req fki_s_folder_update(void *core, const char *id, const char *json);
cc_req fki_s_folder_delete(void *core, const char *id);
cc_req fki_s_folders_reorder(void *core, const char *const *ids, size_t n);
/* 023 */
void fki_sub_parse(fake_core *fk, const jl_val *root);
void fki_sub_free(fake_core *fk);
double fki_tick_sub(fake_core *fk, double now);
const bridge_sub_ops *fki_sub_ops(const fake_core *fk);
/* 022 T050 */
void fki_acct_parse(fake_core *fk, const jl_val *root);
void fki_acct_free(fake_core *fk);
double fki_tick_acct(fake_core *fk, double now);
const bridge_acct_ops *fki_acct_ops(const fake_core *fk);
void fki_us_parse(fake_core *fk, const jl_val *root);
void fki_us_free(fake_core *fk);
double fki_tick_us(fake_core *fk, double now);
const bridge_us_ops *fki_us_ops(const fake_core *fk);
/* 022 T041 */
void fki_groups_parse(fake_core *fk, const jl_val *root);
void fki_groups_free(fake_core *fk);
double fki_tick_groups(fake_core *fk, double now);
const bridge_group_ops *fki_group_ops(const fake_core *fk);
/* 会话对象改一个字符串键（val NULL 删掉该键）、换成员表（JSON 数组文本）、加一个会话（夹具 chats[] 一项的 JSON 文本）；
 * 新文档留到销毁。fki_chat_add 没有空位或解析失败返回 NULL */
bool fki_chat_set_str(fake_core *fk, fk_chat *c, const char *key, const char *val);
bool fki_chat_set_members(fake_core *fk, fk_chat *c, const char *json);
fk_chat *fki_chat_add(fake_core *fk, const char *entry_json);

#endif
