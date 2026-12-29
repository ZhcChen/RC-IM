/* 视图快照（022 T079）：不可变、引用计数的会话列表与时间线窗口快照，以及发布槽与代号。核心内部使用。
 *
 * 模型：
 *   - 写入方（核心后台线程、存储线程、以后的同步代码）用 cc_snap_*_build 从 JSON 行装配一个快照（引用计数 1，未发布），
 *     再用 cc_snap_*_publish 放进集线器（hub）的槽里；发布时取全局代号 ++gen 写进快照，旧快照的槽引用随即放掉。
 *   - 读方（界面线程）每帧先读代号（会话列表与全局代号是无锁原子读），变了才 acquire：在短锁内取指针并把引用计数加一，
 *     之后读字段不持任何锁；用完 release，最后一个引用释放时整块回收。快照自带 arena，不引用 hub、core 或 db，
 *     所以 release 可以在任何线程、甚至 cc_core_destroy 之后调用。
 *   - 条件发布：写入方在开始装配前记下 base = cc_snap_hub_gen()，发布时传 base；若该槽在 base 之后已发布过更新的快照，
 *     或 hub 在 base 之后被重置（退出登录、换账号），本次发布作废（快照被释放，返回 0），避免慢的装配覆盖新数据、
 *     或把上一账号的数据放回去。传 CC_SNAP_ANY 无条件发布。
 *   - 时间线按 room_id 分槽，最多 CC_SNAP_TIMELINES 个。满了要淘汰时先在“没被读方持有”的槽里挑最久未用的
 *     （持有 = 当前快照引用数 > 1，或替换时上一版仍被读方持有、之后还没人 acquire 新版）；都被持有时在全部槽里挑最久未用的。
 *     发布、acquire、cc_snap_timeline_gen 都刷新“用过”的时刻。
 *   - 关闭或淘汰的会话记下代号（最近 CC_SNAP_GONE 个，更早的合并成一个下界）：base 早于它的发布作废，
 *     晚到的旧加载不会把已关闭的会话放回来、也不会挤掉别的会话。 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "chatly_core.h"

#define CC_SNAP_ANY UINT64_MAX
#define CC_SNAP_TIMELINES 16
#define CC_SNAP_GONE 64

typedef struct cc_snap_hub cc_snap_hub;
struct cc_db; /* db.h */

/* notify 在每次发布、关闭、重置之后（锁外）调用，可为 NULL；核心接 cc_config.wake。 */
cc_snap_hub *cc_snap_hub_new(void (*notify)(void *), void *user);
/* 放掉 hub 持有的引用（读方持有的快照照常有效）。 */
void cc_snap_hub_free(cc_snap_hub *h);
/* 全局代号：任何槽发布、关闭或重置都会递增。无锁。 */
uint64_t cc_snap_hub_gen(cc_snap_hub *h);
/* 清空全部槽（退出登录、换账号），之后以更早的 base 发布的一律作废。 */
void cc_snap_hub_reset(cc_snap_hub *h);

/* ---- 会话列表 ---- */
/* 输入与 meta 就是公开的夹具构造类型（chatly_core.h），字段说明见那里 */
typedef cc_chat_row_in cc_snap_chat_in;
typedef cc_chat_list_meta cc_snap_chats_meta;

/* 装配（不发布）；meta 可为 NULL。成功返回 0，内存不足 CC_ERR_NOMEM。行按传入顺序保存（调用方负责排序）。 */
int cc_snap_chats_build(const cc_snap_chat_in *in, size_t n, const cc_snap_chats_meta *meta, cc_chat_list_view **out);
/* 发布并交出 v 的引用（无论成败）。成功返回新代号，作废返回 0。 */
uint64_t cc_snap_chats_publish(cc_snap_hub *h, cc_chat_list_view *v, uint64_t base);
/* 取当前快照（引用 +1）；没有为 NULL。 */
const cc_chat_list_view *cc_snap_chats_acquire(cc_snap_hub *h);
/* 当前会话列表快照的代号，没有为 0。无锁。 */
uint64_t cc_snap_chats_gen(cc_snap_hub *h);

/* ---- 时间线窗口 ---- */
typedef cc_timeline_item_in cc_snap_msg_in;
typedef cc_timeline_meta cc_snap_timeline_meta;

/* room_id 必填（非空且不超过 CC_DB_ID_MAX 字节），否则 CC_ERR_INVALID。条目按传入顺序（调用方负责升序）。 */
int cc_snap_timeline_build(const char *room_id, const cc_snap_msg_in *in, size_t n, const cc_snap_timeline_meta *meta,
                           cc_timeline_view **out);
uint64_t cc_snap_timeline_publish(cc_snap_hub *h, cc_timeline_view *v, uint64_t base);
const cc_timeline_view *cc_snap_timeline_acquire(cc_snap_hub *h, const char *room_id);
/* 该会话当前时间线快照的代号，没有槽为 0（短锁）。 */
uint64_t cc_snap_timeline_gen(cc_snap_hub *h, const char *room_id);
/* 关闭一个会话的槽（读方已持有的不受影响）；没有该槽时也记下关闭代号（之前开始装配、晚到的发布作废）。 */
void cc_snap_timeline_drop(cc_snap_hub *h, const char *room_id);

/* ---- 从账号本地数据装配并发布（同步读盘：只在核心后台线程调用，规则同 db.h 的同步操作） ----
 * 会话列表：cc_db_chats_load（按位置）+ 草稿内存镜像，source = CC_VIEW_SRC_CACHE，validated_at_ms 取 db 的记录。
 * 时间线：cc_db_msgs_latest(limit)（升序、含待发行），has_more_after = false；has_more_before = 缓存里还有比窗口更早的
 * （缓存行数 > 取到的条数）或缓存状态说服务端还有更早的。
 * base 语义同发布；res 可为 NULL：gen 为新代号（作废为 0），count / skipped 为装配出的条数与解码失败跳过的条数。
 * 读盘失败返回 db 的错误码且不发布。limit 为 0 时取 50，超过 CC_DB_MAX_MSGS 按它算。 */
typedef struct {
    uint64_t gen;
    size_t count, skipped;
} cc_snap_load_result;
int cc_snap_load_chats(cc_snap_hub *h, struct cc_db *db, uint64_t base, cc_snap_load_result *res);
int cc_snap_load_timeline(cc_snap_hub *h, struct cc_db *db, const char *room_id, size_t limit, uint64_t base,
                          cc_snap_load_result *res);
/* 异步本地缓存预显（供独立 cache_worker 线程调用）：仅在本地确有消息且房间尚无权威快照时填入，
 * 绝不覆盖主 worker 已发布的 LOADING / SERVER 快照，也不使并发中的权威时间线发布被判过期。 */
int cc_snap_load_timeline_precache(cc_snap_hub *h, struct cc_db *db, const char *room_id, size_t limit, uint64_t base,
                                   cc_snap_load_result *res);

/* 测试用：当前还活着（未回收）的快照个数（进程内全部 hub 合计）。 */
long cc_snap_test_live(void);
/* 测试用（单线程）：第 decode_at 次行解码、第 draft_at 次草稿摘要分配按内存不足处理（从 1 数，0 = 不注入）。 */
void cc_snap_test_faults(int decode_at, int draft_at);
