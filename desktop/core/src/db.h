/* 账号本地数据层：数据表与落盘规则（022 T078）。核心内部使用；建在自写存储（store.h / kvlog.h，T077）之上。
 *
 * 一个已登录账号一个 cc_db：打开账号目录（持 LOCK 实例锁）并启动一个**存储线程**。所有读写磁盘的操作都在存储线程上
 * 按提交顺序串行执行：
 *   - 同步操作（本头文件里没有 _async 说明的函数）：提交后等存储线程执行完再返回，只给核心后台线程（网络、同步）用，
 *     不得在界面线程调用（可能等磁盘），也不得在存储线程内部调用（会自锁）。
 *   - 内存镜像操作（草稿、账号级偏好）：在调用线程上立即改内存镜像并把落盘排进存储线程，不等磁盘，界面线程可调用；
 *     读取只读内存镜像。镜像更新与排队在同一把锁内完成，所以落盘顺序与调用顺序一致（与同步操作之间也一致）。
 * 任何线程都可以调用；cc_db_close 之后不得再用。
 *
 * 账号目录里的文件（名字见 store.h 的编码规则）：
 *   meta.dat           {"schema":1,"persist":bool,"scrub_pending":bool,"chats_validated_at":ms}；schema 比当前新则拒绝打开
 *                      （CC_ERR_FORMAT）。scrub_pending：切到非持久化后的清理还没完成
 *   chats.log          会话表：键 room_id，排序键 = 列表位置（服务端顺序），值 = 服务端会话 JSON 原文
 *   rooms.log          已缓存消息的会话：键 room_id，排序键 = 最近访问（毫秒，淘汰用），值 = 缓存状态（has_more、校验时间）
 *   m-<room_id>.log    每个会话的消息：键 = 消息 ID（服务端行）或 "local-<UUID>"（本地待发行），排序键 = created_at 微秒
 *   outbox.log         本地待发行索引：键 room_id 0x1F local_id，用于重启后找回待发消息
 *   drafts.log         草稿：键 room_id，值 = 正文（UTF-8）
 *   translations.log   翻译缓存：键 room_id 0x1F message_id 0x1F SHA-256(原文、源语言、目标语言、引擎)，排序键 = 最近使用，
 *                      值 = 'T' + 消息 created_at 微秒（8 字节小端）+ 结果 JSON
 *   drafts-clear.dat   草稿清空没完成的标记（有它时打开账号先清草稿再加载）
 *   caches-clear.dat   缓存清理没完成的标记（有它时打开账号先删会话表、已确认消息、缓存状态、翻译再用；待发行保留）
 *   *.log.compact      压实临时文件（只在压实中途崩溃后残留）；各种清理一并删除
 *   prefs.dat          账号级偏好（prefs.h，T086）
 *   chatlist.dat       会话列表附属数据（T080，chat_sync.c 定义内容：会话分组与增量游标、通用设置）；手动退出的缓存清理一并删除
 *   friends.dat        好友列表缓存（T040，friends.c 定义内容）；手动退出的缓存清理一并删除
 *   stickers.dat       我的贴纸包缓存（T034，stickers.c 定义内容）；手动退出的缓存清理一并删除
 *   usersettings.dat   服务端用户设置缓存（T050，usersettings.c 定义内容）；手动退出的缓存清理一并删除
 *
 * 规则（字段与取值依据：api/src/models/mod.rs MessageResponse / ChatSummary，ios-app ChatHistorySync.swift，
 * desktop-flutter message_cache.dart / chat_cache.dart / translation_result_cache.dart，desktop-macos
 * MacRelayAwareMessageCacheStore.swift、ChatDraftStore.swift）：
 *   - 去重：同一会话里消息按 room_id + id 唯一（每会话一个日志、ID 为键），重复写入即覆盖。
 *   - 待发：本地行的 ID 为 "local-" + 小写 UUID（同时是发送幂等键），状态 sending / failed / uncertain；
 *     服务端回执用 cc_db_msg_confirm 合并：先写服务端行（记下 local_id）再删本地行，两步之间崩溃时，
 *     重开该会话时按服务端行里的 local_id 删掉残留的本地行。服务端行先经广播到达也只是覆盖同 ID 的行。
 *   - 截断：cutoff = max(history_cleared_at, chat_deleted_at)，删除 created_at <= cutoff 的已确认行（与 iOS
 *     ChatHistoryReconciler 一致：保留严格晚于 cutoff 的），待发行不动；删掉了已确认行时 has_more 置 false。
 *     翻译按写入时记下的消息时间删（<= cutoff 或时间未知），不管该会话有没有消息日志。
 *   - 删除后压实：截断、删除消息（cc_db_msgs_apply 的 delete_ids、加密行覆盖）之后立即压实该会话的消息日志（最多 500 条），
 *     被删的正文不留在日志文件的旧记录里；整个文件删除的情况不需要。翻译日志（最多 1 万条）与会话表（最多 1 万行）：
 *     加密消息引起的删除立即压实；撤回、删除、截断、删会话引起的删除延后约 2 秒合并成一次（cc_db_flush 与关闭时立即做），
 *     截断或删除了消息时会话表也延后压实一次（旧记录里的 last_message 预览）。压实失败时按退避（1 秒起、最长 60 秒）重试，
 *     不影响该操作的其余步骤（缓存状态照常写）与返回值；cc_db_flush 立即重试，仍失败时如实返回错误。句柄丢失（kvlog
 *     替换后重开失败）时关闭并重开；固定日志重开也失败时留空，下个任务前与到期的维护里再开（空闲时也会按退避去开）。
 *     进程在延后窗口内崩溃时，被删的译文 / 预览留在旧记录里直到自动压实。
 *   - 翻译日志不可用（句柄丢了且重开失败）或删译文出错时，消息侧的处理照常进行（删本地行、写缓存状态、压实消息日志）；
 *     没删成的会话记下，翻译日志可用后删掉该会话的全部译文并立即压实（宁可多删，译文可重新获取）。
 *   - 截断时的翻译：按会话的内存索引（条数、消息时间下界）先判断，该会话没有译文或下界晚于 cutoff 时不扫描、不读值；
 *     需要逐条判断时值读不出来的按时间未知处理（删）。
 *   - 不落盘：消息运行模式不是“持久化 + 明文”（server_storage_mode = relay_only 或 content_audit_mode = e2ee，
 *     由调用方据 GET /settings/message-runtime 判断后 cc_db_set_persist(false)）时，消息、待发行、翻译缓存都不写，
 *     切换时删掉已有的，会话表里的 last_message 去掉后再写；单条消息带 encrypted_content 或 encryption_metadata 时
 *     任何模式下都不写（并删掉同 ID 的旧行及其翻译）；会话的 last_message 里这两个字段任何模式下都去掉（与 Flutter
 *     ChatMessagePreview 缓存白名单一致）。草稿与账号级偏好不受影响（与 Swift / Flutter 一致）。
 *     切换清理先在 meta 里记 scrub_pending 再动手，全部成功才清掉；没清完（删文件失败、中途崩溃）时，打开账号与再次
 *     cc_db_set_persist(false) 都会重试，非持久化下发现残留（消息日志、压实临时文件、缓存状态 / 待发 / 翻译条目、
 *     last_message）也会再清。
 *   - 容量：每会话最多 CC_DB_MAX_MSGS 条已确认消息（超出删最旧的并置 has_more）；最多 CC_DB_MAX_ROOMS 个会话
 *     有消息缓存（按最近访问淘汰，待发行保留）；翻译缓存最多 CC_DB_MAX_TRANSLATIONS 条（按最近使用淘汰）。
 *   - 只有 cc_db_msgs_replace（服务端最新一页整体替换）能建立一个会话的消息缓存；cc_db_msgs_apply、cc_db_msg_confirm
 *     对没有缓存的会话不写服务端行（避免只有零星几条、中间有缺口的假缓存，也不留孤立日志），待发行除外。
 *   - 手动退出：cc_db_clear_caches 删会话表、消息、待发、翻译；cc_db_drafts_clear 删草稿（被动结束也删，与 iOS 一致）。
 *     两者都先落标记（caches-clear.dat / drafts-clear.dat）再删，文件删不掉时清零兜底（草稿为逐条删再压实），全部成功才去标记；
 *     没完成时关闭前再试一次，之后打开该账号先清再用，上一会话的数据不会在下次登录时出现。草稿清空失败时内存镜像照样清空，
 *     之后的草稿写入前按退避重试。账号数据没打开（打开失败）时手动退出用 cc_db_wipe_account_caches 按目录删。
 *     取舍：只有手动退出当场的那次 cc_db_clear_caches 连待发行与待发索引一起删（与 macOS clearLocalStateAfterLogout 一致）；
 *     由标记驱动的缓存清理（打开时执行 caches-clear.dat、关闭时重试）一律保留待发行（"local-" 行）与 outbox.log，只删会话表、
 *     缓存状态、已确认消息与翻译——标记执行时可能已经有本次会话（打开时清理失败后照常使用）或另一个实例（见
 *     cc_db_wipe_account_caches 遇 BUSY）新写、还没发出去的消息。代价：手动退出当场清理失败时，那次会话的待发消息会留到
 *     该账号下次登录（重启后按待发恢复）。有待发行的消息日志只删已确认行再压实（不清零兜底）；打不开或压实失败时标记留着再试。
 *     草稿标记的规则不变（执行时照清草稿）。
 *   - 存储线程上的异步落盘失败只记日志与计数（cc_db_flush 返回），内存镜像照常生效。 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define CC_DB_SCHEMA 1
#define CC_DB_MAX_MSGS 500            /* 每会话已确认消息上限（Flutter maxMessagesPerRoom） */
#define CC_DB_MAX_ROOMS 200           /* 有消息缓存的会话上限（Flutter maxRooms） */
#define CC_DB_MAX_TRANSLATIONS 10000  /* 翻译缓存条数（Flutter maxEntries） */
#define CC_DB_READ_MIRROR 512         /* 已读镜像最多记这么多个会话 */
#define CC_DB_OPEN_LOGS 32            /* 同时打开的消息日志（文件句柄上限，按最近使用关闭） */
#define CC_DB_ID_MAX 256              /* room_id、消息 ID 的最大字节数 */
#define CC_DB_MSG_MAX ((size_t)1 << 20)     /* 单条消息 JSON 上限 */
#define CC_DB_CHAT_MAX ((size_t)256 << 10)  /* 单个会话 JSON 上限 */
#define CC_DB_DRAFT_MAX ((size_t)256 << 10) /* 单个草稿上限 */
#define CC_DB_TR_MAX ((size_t)128 << 10)    /* 单条翻译结果上限（Flutter _maxResultBytes） */
#define CC_DB_LOCAL_PREFIX "local-"

typedef struct cc_db cc_db;

/* 打开（不存在则创建）账号数据并启动存储线程。account 为用户 ID。另一个实例已打开返回 CC_ERR_BUSY；
 * 更新版本写的数据返回 CC_ERR_FORMAT（不改动文件）。 */
int cc_db_open(const char *data_dir, const char *account, cc_db **out);
/* 执行完已排队的操作、停止存储线程、关闭文件。NULL 安全。 */
void cc_db_close(cc_db *db);
/* 等已排队的操作都执行完，并立即做延后与待重试的压实；返回上次 flush 以来异步落盘遇到的第一个错误并清零，没有时返回
 * 这次立即做的压实里的第一个失败（失败的已按退避排定重试），都没有为 0。 */
int cc_db_flush(cc_db *db);

/* RFC 3339 时间 → Unix 微秒（保留到微秒，服务端时间带 6 位小数）；无法解析返回 0。 */
int64_t cc_db_time_us(const char *iso);

/* ---- 运行模式 ---- */
bool cc_db_persist(cc_db *db);
/* 记下当前消息运行模式（写 meta.dat）。由 true 变 false 时删除全部消息、待发行与翻译缓存，并去掉会话表里的 last_message；
 * 清理没完成返回错误（模式照样切换），之后再以 false 调用或重开账号都会重试；已是 false 时发现残留也会再清。 */
int cc_db_set_persist(cc_db *db, bool persist);

/* ---- 会话表 ---- */
typedef struct {
    const char *room_id;
    const char *json; /* 服务端会话对象（ChatSummary），room_id 字段须与 room_id 相同 */
} cc_db_chat_in;

typedef struct {
    char *room_id;
    int64_t pos;
    char *json;
} cc_db_chat;

/* 用服务端完整列表整体替换（顺序即列表位置）：内容和位置都没变的行不重写，不在新列表里的删除；同一 room_id 重复出现取第一个。
 * 任一行不合法（不是对象、room_id 不符、超长）返回 CC_ERR_INVALID 且不做任何改动。*written 为实际写入的行数（可为 NULL）。 */
int cc_db_chats_replace(cc_db *db, const cc_db_chat_in *in, size_t n, int64_t validated_at_ms, size_t *written);
/* 单行写入或覆盖（实时事件）；pos 为排序位置。 */
int cc_db_chat_put(cc_db *db, const char *room_id, int64_t pos, const char *json);
int cc_db_chat_remove(cc_db *db, const char *room_id);
/* 按位置读出全部（启动时先显缓存）。*validated_at_ms 为上次 replace 的时间（没有为 0）。 */
int cc_db_chats_load(cc_db *db, cc_db_chat **out, size_t *n, int64_t *validated_at_ms);
void cc_db_chats_free(cc_db_chat *rows, size_t n);

/* ---- 消息 ---- */
enum { CC_DB_SENT = 0, CC_DB_SENDING = 1, CC_DB_FAILED = 2, CC_DB_UNCERTAIN = 3 };

typedef struct {
    char *id;
    int64_t sort_us;  /* created_at 微秒 */
    int state;        /* CC_DB_* */
    char *local_id;   /* 待发行为自己的 ID；由待发行合并来的服务端行为原 local_id；否则 NULL */
    char *json;       /* 消息对象（服务端 MessageResponse，或本地待发行按同样形状构造） */
} cc_db_msg;

typedef struct {
    bool cached;            /* 有消息缓存（经 cc_db_msgs_replace 建立） */
    bool has_more;          /* 缓存最旧一条之前服务端还有更早的 */
    int64_t validated_at_ms;
    size_t confirmed;       /* 已确认行数 */
    size_t pending;         /* 待发行数 */
} cc_db_room_info;

/* 用服务端最新一页整体替换：不在新页里的已确认行删除（待发行保留），建立缓存状态。jsons 为消息对象。
 * 加密消息跳过；非持久化模式什么都不写（返回 0）。 */
int cc_db_msgs_replace(cc_db *db, const char *room_id, const char *const *jsons, size_t n, bool has_more,
                       int64_t validated_at_ms);
/* 增量：写入/覆盖 upserts，删除 delete_ids（任意行，含待发行）。has_more：-1 不变，0/1 设置。没有缓存状态时只执行删除。 */
int cc_db_msgs_apply(cc_db *db, const char *room_id, const char *const *upserts, size_t nu, const char *const *delete_ids,
                     size_t nd, int has_more);
/* 本地待发行：local_id 须为 "local-" + 小写 UUID，json 的 id 字段须等于 local_id、created_at 为本机时间。
 * state 为 SENDING / FAILED / UNCERTAIN。覆盖同 ID 的行。 */
int cc_db_msg_put_pending(cc_db *db, const char *room_id, const char *local_id, int state, const char *json);
/* 改待发行状态；行不存在返回 1。 */
int cc_db_msg_set_state(cc_db *db, const char *room_id, const char *local_id, int state);
/* 服务端回执：会话有缓存状态时写服务端行（记下 local_id），再删本地行与待发索引；没有缓存状态只删本地行（日志空了删文件），
 * 没有日志什么都不建。加密回执不写，并删同 ID 的旧行与翻译。 */
int cc_db_msg_confirm(cc_db *db, const char *room_id, const char *local_id, const char *server_json);
/* 最新的 limit 条（升序，含待发行）。info 可为 NULL。没有日志时返回 0 条。会刷新该会话的最近访问时间。 */
int cc_db_msgs_latest(cc_db *db, const char *room_id, size_t limit, cc_db_msg **out, size_t *n, cc_db_room_info *info);
/* 严格早于 (sort_us, id) 的 limit 条（升序）。 */
int cc_db_msgs_before(cc_db *db, const char *room_id, int64_t sort_us, const char *id, size_t limit, cc_db_msg **out,
                      size_t *n);
/* 一条（不存在返回 1）。 */
int cc_db_msg_get(cc_db *db, const char *room_id, const char *id, cc_db_msg *out);
/* 会话 room_id 里 id 这条是否“已知已读”：本次打开 db 以来写入的服务端行（cc_db_msgs_replace / apply / confirm）中，
 * 该会话最近一条带 status "read" 的就是它。只查内存（不排存储线程、不碰磁盘），任意线程；每个会话只记一条，
 * 最多 CC_DB_READ_MIRROR 个会话。重启后要等再写入（打开会话取历史、对账）才知道。 */
bool cc_db_msg_read_known(cc_db *db, const char *room_id, const char *id);
/* 已读镜像的代号：每变一次加一（核心后台线程每条命令后比较，变了就让会话列表重新发布）。任意线程。 */
uint64_t cc_db_read_mirror_gen(cc_db *db);
void cc_db_msgs_free(cc_db_msg *rows, size_t n);
void cc_db_msg_clear(cc_db_msg *m);
/* 按可见起点截断（cutoff_us = max(history_cleared_at, chat_deleted_at)，0 不截断）；同时删掉该会话消息时间 <= cutoff
 * （或时间未知）的翻译缓存，没有消息日志的会话也删。删了行就压实。 */
int cc_db_msgs_truncate(cc_db *db, const char *room_id, int64_t cutoff_us, size_t *removed);
/* 会话对象里的截断点：max(history_cleared_at, chat_deleted_at) 微秒；都没有为 0。chat_json 不合法也返回 0。 */
int64_t cc_db_chat_cutoff_us(const char *chat_json);
/* 删除一个会话的全部本地消息（含待发行）、缓存状态与翻译。 */
int cc_db_room_clear(cc_db *db, const char *room_id);

/* 有待发行的会话与其 local_id（重启后恢复发送）。*out 为 2 * n 个字符串：room_id, local_id, room_id, local_id …
 * 索引与消息日志对不上的项（崩溃残留：日志文件或行确实不在）顺便清掉；日志暂时打不开的项保留（这次不返回，下次再核对）。 */
int cc_db_outbox(cc_db *db, char ***out, size_t *n);
void cc_db_strings_free(char **v, size_t n);

/* ---- 草稿（内存镜像；界面线程可调用） ---- */
/* 去掉首尾空白后为空等同删除。text 须是合法 UTF-8 且不超过 CC_DB_DRAFT_MAX。返回 0 或 CC_ERR_INVALID / CC_ERR_TOO_BIG；
 * *changed 可为 NULL。 */
int cc_db_draft_set(cc_db *db, const char *room_id, const char *text, bool *changed);
/* 同 cc_db_draft_set，另报告会话列表摘要（有无草稿或摘要文字）是否变了；内容没变时不复制、不排队。两个输出都可为 NULL。 */
int cc_db_draft_put(cc_db *db, const char *room_id, const char *text, bool *changed, bool *preview_changed);
char *cc_db_draft_get(cc_db *db, const char *room_id); /* malloc 副本，没有为 NULL */
/* 摘要（cc_utf8_line_preview，最多 CC_DB_DRAFT_PREVIEW 字节）的 malloc 副本，没有为 NULL；不复制全文 */
#define CC_DB_DRAFT_PREVIEW 160
char *cc_db_draft_preview(cc_db *db, const char *room_id);
bool cc_db_draft_has(cc_db *db, const char *room_id);
size_t cc_db_drafts_count(cc_db *db);
int cc_db_drafts_clear(cc_db *db);

/* ---- 翻译缓存 ---- */
typedef struct {
    const char *room_id, *message_id;
    const char *original;  /* 原文（只取摘要，不存原文） */
    const char *source, *target, *engine; /* 可为 NULL（视为空串） */
    /* 以下只在 cc_db_tr_put 时用（不参与键）： */
    int64_t message_sort_us; /* 消息 created_at 微秒（截断按它删）；0 = 不知道（任何截断都会删掉） */
    bool encrypted;          /* 消息是加密的：不写，并删同键旧条目 */
} cc_db_tr_key;

/* 命中返回 0 与 *json（malloc）；没有返回 1。 */
int cc_db_tr_get(cc_db *db, const cc_db_tr_key *k, char **json);
/* json 须为对象且不超过 CC_DB_TR_MAX；非持久化模式或 k->encrypted 时不写（返回 0）。 */
int cc_db_tr_put(cc_db *db, const cc_db_tr_key *k, const char *json);
size_t cc_db_tr_count(cc_db *db);

/* ---- 账号级偏好（prefs.h 的 cc_account_prefs 的内存镜像；界面线程可调用） ---- */
void cc_db_user_prefs_get(cc_db *db, bool *auto_translate, char lang[16]);
/* 非法返回 CC_ERR_INVALID；*changed 为 true 时已排队落盘。 */
int cc_db_user_prefs_set(cc_db *db, bool auto_translate, const char *lang, bool *changed);
char *cc_db_chat_state_get(cc_db *db, const char *room_id);
/* json 为 NULL 删除；规则同 cc_account_prefs_chat_set。 */
int cc_db_chat_state_set(cc_db *db, const char *room_id, const char *json, bool *changed);

/* ---- 手动退出 ---- */
/* 删除会话表、全部消息日志（含待发行）、待发索引、翻译缓存、缓存状态（保留草稿、偏好与 meta）。没清完返回错误并留下
 * caches-clear.dat：关闭时再试，下次打开该账号时先清再用；这两次由标记驱动的重试保留待发行与待发索引（见文件头“手动退出”）。 */
int cc_db_clear_caches(cc_db *db);
/* 账号数据没打开时（打开失败）的手动退出清理：不打开 db，取账号目录的 LOCK 后删全部日志（会话、消息、待发、翻译、
 * 草稿，含压实临时文件）与两个清理标记，meta 只清校验时间（保留运行模式）；prefs.dat 不动。目录不存在返回 0。
 * 没清成时在账号目录写 caches-clear.dat 与 drafts-clear.dat，下次打开该账号时先清再用：另一个实例在用（CC_ERR_BUSY）时
 * 只写这两个标记、不动别的文件；更新版本的数据（CC_ERR_FORMAT）什么都不动（本版本打不开它，标记也没有意义）。
 * 标记由下次打开执行时保留待发行与待发索引（那个实例还没发出去的消息不丢），草稿照清（与被动结束清草稿、iOS 一致）。 */
int cc_db_wipe_account_caches(const char *data_dir, const char *account);

/* ---- 测试用 ---- */
/* 下一次 cc_db_msg_confirm 写完服务端行后“崩溃”（不删本地行与索引，返回 0）。 */
void cc_db_test_crash_after_confirm_put(cc_db *db);
/* 当前打开的消息日志数。 */
size_t cc_db_test_open_logs(cc_db *db);
/* 故障注入：之后 removes 次删除已存在的文件、log_opens 次打开日志（消息日志与草稿重开）返回 CC_ERR_IO（0 = 关闭）。 */
void cc_db_test_faults(cc_db *db, int removes, int log_opens);
typedef struct {
    int compacts;    /* 之后这么多次压实返回 CC_ERR_IO（句柄完好） */
    int lose_handle; /* 之后这么多次压实做完后丢掉句柄（模拟 kvlog 替换后重新打开失败） */
    int zeroes;      /* 删不掉的文件清零兜底失败 */
    int marks;       /* 写清理标记（caches-clear.dat / drafts-clear.dat）失败 */
} cc_db_test_fault_set;
void cc_db_test_faults_ex(cc_db *db, const cc_db_test_fault_set *f);
typedef struct {
    size_t tr_keys_scanned, tr_values_read; /* 删译文（截断、按 ID、整会话）时逐个看过的键数、读过的值数 */
    size_t tr_compactions, chats_compactions, room_compactions;
    size_t drafts_wipes, caches_wipes; /* 草稿清空、缓存清理的执行次数（含重试） */
    size_t msg_gets;                   /* cc_db_msg_get 次数 */
} cc_db_test_counters;
void cc_db_test_counters_get(cc_db *db, cc_db_test_counters *out);
/* 下一次 cc_db_open（打开阶段执行清理标记、加载等）或 cc_db_wipe_account_caches 的故障注入：removes、log_opens 同
 * cc_db_test_faults，f 同 cc_db_test_faults_ex（可为 NULL）。用一次即清除；打开后没用完的计数留在该 db 上。只在单线程测试里用。 */
void cc_db_test_next_open_faults(int removes, int log_opens, const cc_db_test_fault_set *f);
/* 延后压实的时间与压实失败重试的起始间隔（毫秒；默认 2000 与 1000）。 */
void cc_db_test_delays(cc_db *db, uint32_t compact_delay_ms, uint32_t retry_base_ms);

/* ---- 权益收窄擦除（T017） ---- */
/* 改写回调：需要改写时返回 1 并给出 *out（malloc，*out_len 为长度）；不动返回 0；负数为错误（CC_ERR_FORMAT 的行跳过）。 */
typedef int (*cc_db_rewrite_fn)(void *user, const char *json, size_t len, char **out, size_t *out_len);
/* 对每个有消息缓存的会话（rooms.log），msg_fn 判定要改写的已确认行（待发行不看）原地改写（同 ID、排序键、状态、local_id），
 * 删掉这些消息的翻译缓存并立即压实该会话日志；会话表里该会话 last_message.id 命中被改写的消息时用 chat_fn 改写会话行，
 * 最后立即压实会话表（被覆盖的旧记录里不留原文）。压实失败按既有规则退避重试，不影响返回值。
 * 同步（只给核心后台线程用）。返回第一个错误（内存不足时中止）；*rewritten 为改写的消息条数（可为 NULL）。 */
int cc_db_msgs_rewrite_all(cc_db *db, cc_db_rewrite_fn msg_fn, cc_db_rewrite_fn chat_fn, void *user, size_t *rewritten);

/* ---- 会话列表附属数据（T080）：一个 JSON 对象，内容由 chat_sync.c 定义（分组、增量游标、通用设置），原子写 ----
 * 不含消息正文（非持久化模式下照常保存）；手动退出的缓存清理（cc_db_clear_caches、标记驱动的重试、
 * cc_db_wipe_account_caches）一并删除。同步（只给核心后台线程用）。 */
#define CC_DB_CHATLIST_NAME "chatlist"
#define CC_DB_CHATLIST_MAX ((size_t)4 << 20)
/* 读出；没有返回 1（*json 为 NULL）。 */
int cc_db_chatlist_get(cc_db *db, char **json);
/* 整体写入（json 须是对象、不超过 CC_DB_CHATLIST_MAX）；NULL 删除。 */
int cc_db_chatlist_put(cc_db *db, const char *json);

/* ---- 好友列表缓存（T040）：一个 JSON 对象，内容由 friends.c 定义，原子写；清理规则同 chatlist.dat。
 * 同步（只给核心后台线程用）。 */
#define CC_DB_FRIENDS_NAME "friends"
#define CC_DB_FRIENDS_MAX ((size_t)16 << 20)
/* 读出；没有返回 1（*json 为 NULL）。 */
int cc_db_friends_get(cc_db *db, char **json);
/* 整体写入（json 须是对象、不超过 CC_DB_FRIENDS_MAX）；NULL 删除。 */
int cc_db_friends_put(cc_db *db, const char *json);

/* ---- 其他账号级 JSON 缓存：一个 JSON 对象，原子写；清理规则同 chatlist.dat。name 只能是下列之一（其他返回 INVALID）：
 *   stickers.dat       我的贴纸包（T034，stickers.c 定义内容）
 *   usersettings.dat   服务端用户设置最近确认的一份（T050，usersettings.c 定义内容）
 * 同步（只给核心后台线程用）。 */
#define CC_DB_STICKERS_NAME "stickers"
#define CC_DB_USERSET_NAME "usersettings"
#define CC_DB_BLOB_MAX ((size_t)16 << 20)
/* 读出；没有返回 1（*json 为 NULL）。 */
int cc_db_blob_get(cc_db *db, const char *name, char **json);
/* 整体写入（json 须是对象、不超过 CC_DB_BLOB_MAX）；NULL 删除。 */
int cc_db_blob_put(cc_db *db, const char *name, const char *json);
