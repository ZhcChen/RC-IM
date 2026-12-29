/* 时间线同步（022 T081）：每个打开的会话一个内存窗口，分页（before_id / since_id / around_id）、合并、缺口检测、
 * 断线补拉（017 room_seq 优先，缺失回落 since_id），结果写入账号本地数据（db.c）并发布时间线快照（snapshot.c）。核心内部使用。
 *
 * 线程：
 *   - cc_tl_register / cc_tl_close / cc_tl_coalesce_* / cc_tl_ws_* 任意线程可调（只持 tl 自己的短锁）。
 *   - cc_tl_run 与全部 cc_tl_hook_* / cc_tl_apply_cutoff / cc_tl_reset 只在核心后台线程调用：窗口数据只由后台线程读写，
 *     不加锁；网络请求在后台线程上同步执行（与其他命令串行，退出登录、会话结束、换账号的收尾也在同一线程上）。
 *   - 会话结束回调可能在本模块的请求里同步发生（cc_auth_call → 收尾 → cc_tl_reset）：reset 只把房间移进待回收表并标记关闭，
 *     正在执行的命令在请求返回后发现房间已关闭就丢弃结果；待回收表只在 cc_tl_run 的入口与出口释放。
 *
 * 窗口模型（与 Flutter ConversationController、iOS ChatDetailController 对照）：
 *   - LATEST：窗口贴着最新消息。打开会话先显示缓存（db 最新 page 条，含待发行），再拉最新一页：缓存游标在页内、页不满或页内最旧
 *     一条不晚于游标时视为连续，按 ID 合并并对账（页的时间范围内本地多出的已确认行删除；页不满时下界放开）；否则从游标补拉
 *     （最多 catchup_pages 页），超页时只保留最新一页（CC_EV_TIMELINE_RESET，RELOAD）。
 *   - DETACHED：跳转（around_id）得到的窗口与当前窗口不重叠时进入；has_more_after 为 true，实时消息不并入窗口（只推
 *     CC_EV_TIMELINE_INCOMING）。向后翻页（since_id）收到不满一页时接回 LATEST。再次打开会话即“回到最新”。
 *   - 窗口最多 window_max 条：向前翻页超出时从新的一端截掉（进入 DETACHED），补拉、实时、向后翻页超出时从旧的一端截掉。
 *   - 迟到结果作废：打开、跳转、关闭会在界面线程上给该房间换一个新 epoch（取自 tl 全局单调计数：关闭后重开的房间不会与
 *     关闭前排队的命令撞号）；排队的命令带着提交时的 epoch，执行前与每次请求返回后比较，不同即丢弃。快照发布另有 hub 的
 *     条件发布兜底（关闭后晚到的发布作废）。被取代的命令设过的 loading 位在命令结束时统一清掉。
 *   - 打开的会话最多 CC_SNAP_TIMELINES 个，按“最近使用”（打开、跳转、界面 acquire / 读代号，cc_tl_touch）淘汰最久没用的：
 *     停同步、撤快照（cc_snap_timeline_drop），并推 CC_EV_TIMELINE_RESET（CC_TL_RESET_CLOSED）。
 *
 * 缺口（CC_TL_GAP_BEFORE，标在缺口之后的第一条上）：
 *   - 实时消息带 room_seq 且大于“连续已同步序号 + 1”；或本条连接（WS 每次就绪 epoch + 1）还没补拉确认过，又比窗口里已确认的都新。
 *     发现缺口即排一次补拉（同一房间只排一个；失败后按 1/2/5/10 s 退避定时重试（核心后台线程的定时等待，ops.schedule），
 *     一直到成功；退避期内的新缺口不另发请求，WS 重新就绪不受退避限制）。有未补的缺口时快照标 CC_VIEW_STALE。
 *   - 打开会话时缓存与最新页之间不连续、而补拉失败：最新页并入窗口，最旧一条标缺口；游标留在缓存处，下次补拉从那里继续。
 *   - 补拉成功后清除全部缺口标记。
 *
 * 补拉游标（017 FR-023）：游标只由服务端返回的连续结果推进（最新页、补拉、序号恰为 +1 的实时消息），不因跳号或未确认连接上的
 * 实时消息前进。带序号时用 GET /rooms/{id}/messages/sync?after_seq=（limit 100，has_more 时续拉，最多 catchup_pages 页；
 * latest_seq - after_seq 超过 backlog 直接按超页处理）；服务端回 404 或消息没有序号时回落 since_id（limit = page，满页且游标前进时续拉）。
 *
 * 本地数据：只在“已与服务端确认连续”时写 db（db 的缓存始终是一段贴着最新的连续消息）。DETACHED 窗口不写；未确认连接上的实时
 * 消息不写（补拉成功后随补拉结果一起写）；向前翻页只在锚点（窗口最旧一条）就在 db 里时才读写 db（跳转并入的更早行不在 db，
 * 接着翻页写进去会在缓存里留空洞）。没有缓存的会话用最新页 cc_db_msgs_replace 建立缓存；页不满（服务端只有这些）时也整体替换。
 *
 * 空的最新页（服务端对本人没有可见消息）：消息运行模式是 relay_only 时服务端列表恒为空（api/src/handlers/message.rs
 * list_messages 的 is_relay_only_runtime 分支），不说明任何问题，窗口与缓存都不动；否则可信，窗口里的已确认行连同缓存一起
 * 清空（推 CC_EV_TIMELINE_RESET RELOAD）。运行模式未知（还没拉到通用设置）按可信处理。
 *
 * since_id 的结果（补拉回落、向后翻页）：服务端按 room_seq 取锚点之后的行，锚点与行都有序号时按序号判断“在锚点之后”，
 * 没有序号才按 (created_at, id)；续拉的下一个锚点取序号最大的一条。
 *
 * 事件顺序：CC_EV_TIMELINE_RESET 一律在新快照发布之后推出（界面收到 RESET 时取到的已是新窗口）。 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "api.h"
#include "chatly_core.h"

struct cc_db;
struct cc_snap_hub;

/* 内部命令号（core.c 的命令队列，号段 150–159） */
enum {
    CC_TL_CMD_OPEN = 150,    /* a = room_id；打开或回到最新 */
    CC_TL_CMD_OLDER = 151,   /* a = room_id */
    CC_TL_CMD_NEWER = 152,   /* a = room_id */
    CC_TL_CMD_AROUND = 153,  /* a = room_id，b = 消息 ID */
    CC_TL_CMD_CATCHUP = 154, /* a = room_id（NULL = 全部打开的会话），code = CC_TL_WHY_* */
    CC_TL_CMD_WS = 155,      /* a = 服务端推送原文，code = CC_WSE_* */
    CC_TL_CMD_GC = 156,      /* 释放已关闭的房间 */
    CC_TL_CMD_TEST = 157,    /* 测试用：在后台线程上调用 cc_tl_test_on_worker 设置的函数 */
    CC_TL_CMD_RECONCILE = 158, /* T084 离线对账：a = room_id（NULL = 全部打开的会话） */
};
enum {
    CC_TL_WHY_READY = 1,
    CC_TL_WHY_GAP = 2,
    CC_TL_WHY_RETRY = 3, /* 定时重试（ops.schedule 到点） */
    CC_TL_WHY_JOINED = 4 /* 这个房间的 join 刚生效：即使本连接已确认连续也再补一次（生效前发布的推送收不到） */
};

typedef struct cc_tl cc_tl;

/* 核心提供的操作（ctx 为核心）。全部在后台线程上调用。 */
typedef struct {
    void *ctx;
    /* 带令牌的请求：未登录或期间会话变化时返回 -1 且 res->fail = CC_FAIL_UNAUTHORIZED / CC_FAIL_CANCELLED。res 一律要释放。 */
    int (*call)(void *ctx, const cc_api_req *q, cc_api_result *res);
    /* 当前账号数据（可能为 NULL）。请求之后要重新取：期间会话可能结束、db 已关闭。 */
    struct cc_db *(*db)(void *ctx);
    struct cc_snap_hub *(*hub)(void *ctx);
    /* 推事件；message / payload 所有权转给核心。 */
    void (*emit)(void *ctx, uint32_t kind, cc_req req, int32_t code, char *message, char *payload);
    /* 请求失败的 CC_EV_FAILED（payload 同 CC_FAIL_*）。 */
    void (*fail)(void *ctx, cc_req req, const cc_api_result *r);
    /* 本地原因的 CC_EV_FAILED。 */
    void (*fail_local)(void *ctx, cc_req req, int fail, int code, const char *msg);
    /* 排内部命令（req 为 0）：kind 为 CC_TL_CMD_*，epoch 写入命令。 */
    void (*enqueue)(void *ctx, int kind, const char *room, int code, uint64_t epoch);
    /* 会话的截断点（微秒，0 = 没有）：打开时取一次（核心从会话列表快照读）。可为 NULL。 */
    int64_t (*cutoff)(void *ctx, const char *room);
    /* 消息运行模式是否 relay_only（服务端不存消息，列表恒为空）：1 是，0 不是，-1 不知道。可为 NULL（= 不知道）。 */
    int (*relay_only)(void *ctx);
    /* 请核心在单调时刻 due_ms 之后排一条 CC_TL_CMD_CATCHUP（a = NULL，code = CC_TL_WHY_RETRY）；多次调用取最早的。可为 NULL。 */
    void (*schedule)(void *ctx, uint64_t due_ms);
    /* 发送管线（T082）内存里的待发行：对 room 的每条调用 fn（relay_only 下 db 不落盘，待发行只在这里）。打开会话装配缓存
     * 与跳转窗口接回最新时并入（同 ID 覆盖 db 里的那条）。可为 NULL。 */
    void (*pending)(void *ctx, const char *room,
                    void (*fn)(void *u, const char *local_id, int delivery, int64_t sort_us, const char *json), void *u);
    /* 快照装配时的附加字段（T031 表情回应：服务端消息 JSON 不带 reactions）：返回并入附加字段的新 JSON（malloc），
     * 不需要时 NULL。只影响发布的快照，窗口与 db 里的行不变。可为 NULL。 */
    char *(*decorate)(void *ctx, const char *room, const char *id, const char *json);
    /* 会话的未读数（核心从会话列表快照读；不知道为 0）：打开时按它定首页大小，让第一条未读落在首页里
     * （未读 + 20，夹在 [页大小, 200]，同 Android initialMessagePageSize）。可为 NULL。 */
    int (*unread)(void *ctx, const char *room);
} cc_tl_ops;

cc_tl *cc_tl_new(const cc_tl_ops *ops);
void cc_tl_free(cc_tl *tl); /* 后台线程已结束后调用 */

/* ---- 界面线程（任意线程） ---- */
/* 登记打开（或重新打开）会话：换新 epoch 并写入 *epoch（排队的旧命令随之作废）。超过 CC_SNAP_TIMELINES 个打开的会话时关闭最久没用的
 * （同时撤它的快照、推 CC_EV_TIMELINE_RESET CLOSED）。内存不足返回 CC_ERR_NOMEM。 */
int cc_tl_register(cc_tl *tl, const char *room, uint64_t *epoch);
/* 跳转：换新 epoch（没打开的会话返回 CC_ERR_CLOSED）。 */
int cc_tl_bump(cc_tl *tl, const char *room, uint64_t *epoch);
/* 关闭：排队与进行中的命令结果作废；数据在后台线程释放。返回是否找到。 */
bool cc_tl_close(cc_tl *tl, const char *room);
/* 向前 / 向后翻页的合并：已有同方向的还在排队时返回它的请求号；否则用 submit 提交（持 tl 锁调用，submit 不得回调 tl）。
 * 合并槽在命令开始执行时清掉：执行中再调用会提交新的一条（排在后面，接着上一页再翻），不会拿到一个已经（或马上）结束的请求号。
 * 没打开的会话返回 0。 */
cc_req cc_tl_coalesce(cc_tl *tl, const char *room, bool older, cc_req (*submit)(void *ctx, int kind, const char *room,
                                                                                    uint64_t epoch), void *ctx);
/* 排队中的命令被 cc_cancel 移出（room 为命令的 a，req 为它的请求号）：清掉指向它的合并槽。 */
void cc_tl_cancelled(cc_tl *tl, const char *room, cc_req req);
/* 界面用到了这个会话（acquire / 读代号）：刷新它的“最近使用”时刻（LRU 与快照 hub 一致）。 */
void cc_tl_touch(cc_tl *tl, const char *room);
/* 打开的会话 ID（malloc 的数组，每个元素 malloc；*n 为个数）：核心据此维护 WS 的额外订阅。内存不足返回 NULL 且 *n = 0。 */
char **cc_tl_open_rooms(cc_tl *tl, size_t *n);
/* 该会话是否打开（WS 线程过滤推送用）。 */
bool cc_tl_is_open(cc_tl *tl, const char *room);
/* WS 会话就绪（含重连）：连接 epoch + 1，并排一次全部打开会话的补拉。 */
void cc_tl_ws_ready(cc_tl *tl);
/* WS 一批 join 生效：其中打开着的房间各排一次补拉（CC_TL_WHY_JOINED，不受“已确认连续”跳过）；没打开的不管。
 * rooms 为 NULL 表示不知道是哪些（按全部打开的处理）。 */
void cc_tl_joined(cc_tl *tl, const char *const *rooms, size_t n);

/* ---- 后台线程 ---- */
/* 执行一条 CC_TL_CMD_*；req 为命令号（内部命令为 0），a/b 同上，code、epoch 为命令字段。 */
void cc_tl_run(cc_tl *tl, int kind, cc_req req, const char *a, const char *b, int code, uint64_t epoch,
               cc_net_cancel *cancel);
/* 退出登录、会话结束、换账号：全部房间关闭（数据之后在 cc_tl_run 里释放），序号支持状态复位。 */
void cc_tl_reset(cc_tl *tl);

/* 挂点（T080 / T082 / T083 / T084 接入用；只在后台线程调用；会话没打开时什么都不做并返回 false）。
 * 都会重新发布该会话的快照。json 为服务端 MessageResponse 形状（WS 推送先经 cc_tl_normalize_ws_message）。 */
/* 截断：删掉窗口里 created_at <= cutoff_us 的已确认行（待发行不动），删过时 has_more_before 置 false。db 的截断由调用方做。 */
bool cc_tl_apply_cutoff(cc_tl *tl, const char *room, int64_t cutoff_us);
/* 本地待发行写入或改状态（T082；db 由调用方写）：delivery 为 CC_DELIVERY_*。只并入 LATEST 窗口。 */
bool cc_tl_hook_local(cc_tl *tl, const char *room, const char *local_id, int delivery, const char *json);
/* 发送回执（T082）：删本地行，并入服务端行（记下 local_id），按实时消息的规则做缺口判断；db 由调用方 cc_db_msg_confirm。 */
bool cc_tl_hook_confirm(cc_tl *tl, const char *room, const char *local_id, const char *server_json);
/* 替换已在窗口里的行（T083 已读状态、T084 撤回占位）；不在窗口里的忽略。返回是否替换。 */
bool cc_tl_hook_replace(cc_tl *tl, const char *room, const char *json);
/* 删除窗口里的行（T084 撤回、仅自己删除、批量隐藏）；db 由调用方写。 */
bool cc_tl_hook_remove(cc_tl *tl, const char *room, const char *const *ids, size_t n);

/* 改写窗口里的行（T084 撤回占位、引用占位、对方清空标记）：对每一行调用 fn（id、排序键、是否本地待发行、JSON），
 * 返回 malloc 的新 JSON 表示替换（须保持同一 id 与 created_at），NULL 表示不动。有替换时重新发布。返回替换的条数。 */
typedef char *(*cc_tl_rewrite_fn)(void *u, const char *id, int64_t sort_us, bool local, const char *json);
size_t cc_tl_hook_rewrite(cc_tl *tl, const char *room, cc_tl_rewrite_fn fn, void *u);
/* 窗口里某行的 JSON 副本（malloc），不在窗口或会话没打开为 NULL。 */
char *cc_tl_hook_get(cc_tl *tl, const char *room, const char *id);
/* 只重新发布（T031：decorate 的附加字段变了）。会话没打开返回 false。 */
bool cc_tl_hook_republish(cc_tl *tl, const char *room);

/* ---- 离线对账（T084，019 契约 4.1）：任意线程 ----
 * 实时连接重连后调用：给打开的会话各排一次对账（CC_TL_CMD_RECONCILE，排在同一次就绪的补拉之后）。
 * 对账（只对贴着最新的窗口；跳转窗口回到最新时由打开的对账覆盖）：从最新往前按 before_id 最多拉 reconcile_pages 页
 * （默认 4，到窗口最旧一条或服务端不满页为止），在这些页覆盖的时间范围内（不满页时下界放开）：
 *   - 窗口里本地多出的已确认行删除（撤回、他端仅自己删除、为对方删除、可见起点变化），db 同步删除；
 *   - 窗口与服务端都有、内容不同的行换成服务端的（权益保留的原文、编辑、引用占位），db 同步改；
 *   - 服务端有、窗口没有且落在窗口已确认范围内的行补进来（例如新开通权益后可见的已撤回行）；更新的行留给补拉。
 * 服务端空页（或 relay_only）不对账（整段删除由会话列表的可见起点截断处理，同 iOS ChatHistoryReconciler）。
 * 请求失败时记下待对账，按 1/2/5/10 s 退避定时重试（对账自己的退避，不与补拉共用：补拉一直失败时不拖住对账）。 */
void cc_tl_reconcile(cc_tl *tl);

/* WS 的 message 推送 → MessageResponse 形状（id、created_at = timestamp，去掉 type / message_id / timestamp，补
 * is_deleted / is_edited / is_pinned = false）。不是对象或缺 id / room_id / sender_id 时返回 NULL。malloc。 */
char *cc_tl_normalize_ws_message(const char *text, size_t len);

/* 消息编辑（WS message_update edited 与 cc_msg_edit 成功共用）：把 content（NULL 不改）、is_edited = true、edited_at（NULL 不改）
 * 写进消息 JSON。行上的 edited_at 晚于 edited_at 时（乱序到达的旧编辑）不动并返回 NULL；JSON 不合法也返回 NULL。malloc。 */
char *cc_tl_edit_patch(const char *json, const char *content, const char *edited_at);
/* 同上，另处理译前原文 original_text（只有发送人自己的行带，WS 帧不带）：
 *   CC_TL_ORIG_KEEP：不动（cc_tl_edit_patch 的行为）；
 *   CC_TL_ORIG_SET：本机编辑成功——写成 orig，orig 为 NULL 则清掉（编辑请求没带原文，服务端同样清空）；
 *   CC_TL_ORIG_DROP_IF_NEWER：WS 的 edited 更新——这次编辑比行上的 edited_at 严格更晚（别处的编辑，原文已过期）才清掉，
 *     同一次编辑（本机编辑回执与它的 WS 回声）保留。 */
enum { CC_TL_ORIG_KEEP = 0, CC_TL_ORIG_SET = 1, CC_TL_ORIG_DROP_IF_NEWER = 2 };
char *cc_tl_edit_patch_ex(const char *json, const char *content, const char *edited_at, int orig_mode, const char *orig);

/* ---- 测试用 ---- */
/* 页大小（服务端 limit，默认 50）、窗口上限（默认 1000）、补拉页数上限（默认 10）、序号积压阈值（默认 500）、sync 页大小（默认 100）；
 * 0 = 不改。进程内全局，单线程测试里设置。 */
void cc_tl_test_limits(int page, int window_max, int catchup_pages, int backlog, int sync_page);
/* 打开首页上限与向前翻页每页条数（默认 200 / 100；0 = 不改；cc_tl_test_limits 改页大小时两者随之设成同一大小）。
 * cc_tl_test_reset_limits 一并恢复。 */
void cc_tl_test_open_older(int open_max, int older_page);
/* 对账页数上限（默认 4；0 = 不改）。cc_tl_test_reset_limits 一并恢复。 */
void cc_tl_test_reconcile_pages(int pages);
/* 恢复默认值。 */
/* 补拉页解析失败的重试次数上限（默认 4；0 = 不改）。cc_tl_test_reset_limits 一并恢复。 */
void cc_tl_test_drop_retries(int n);
void cc_tl_test_reset_limits(void);
/* 排一条 CC_TL_CMD_TEST：fn 在后台线程上调用（挂点只能在后台线程用）。 */
void cc_tl_test_on_worker(cc_tl *tl, void (*fn)(cc_tl *, void *), void *user);
/* 读一个打开会话的内部状态（最近一次发布快照时抄下的，任意线程可调）：返回是否打开。 */
typedef struct {
    int mode;            /* 0 LATEST，1 DETACHED */
    size_t count;
    int64_t synced_seq;
    char cursor[128];
    bool synced;         /* 当前连接已确认连续 */
    uint64_t sync_ws;
    bool db_ok;
    int fails;
    int drop_n;          /* 017：补拉页解析失败的连续次数 */
    bool need_reconcile; /* T084：对账失败待重试 */
} cc_tl_test_state;
bool cc_tl_test_state_get(cc_tl *tl, const char *room, cc_tl_test_state *out);
/* 对账失败是否排重试（rec_retryable，318046a20 复核 L1 / L2 的分支测试用） */
bool cc_tl_test_rec_retryable(const cc_api_result *r);
/* 对账的 JSON 语义比较（jv_equal，L4）；不确定时间戳集合：加 n_add 个不同的时间戳（1000、2000…）后 probe 是否算不确定（L3） */
bool cc_tl_test_json_same(const char *a, const char *b);
bool cc_tl_test_unc(size_t n_add, int64_t probe);
/* 当前账号数据（只在后台线程、cc_tl_test_on_worker 的回调里用）。 */
struct cc_db *cc_tl_test_db(cc_tl *tl);
/* 服务端不支持 /messages/sync 的记录（复位后重新探测）。 */
bool cc_tl_test_sync_unsupported(cc_tl *tl);
