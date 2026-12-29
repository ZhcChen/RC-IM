/* 附件（022 T032 核心部分）：本地文件上传后发消息、附件下载到文件。核心内部使用；公开接口见 chatly_core.h “附件”。
 *
 * 协议（服务端 api/src 为准，逐项核对见 docs/reviews/2026-12-08-desktop-cui-core-t032.md）：
 *   POST /rooms/{room}/messages/attachments/signature        {part_type,purpose:"attachment",filename,content_type?,file_size,
 *                                                             hash_value,hash_alg:2} → {key, signature?:{url,method,headers}}
 *                                                             （没有 signature 是秒传：对象已在，跳过 PUT）
 *   PUT <signature.url>                                       签名头原样带上，不带鉴权头（transfer.c）
 *   POST /rooms/{room}/messages/attachments/multipart/initiate 同上字段（file_size 须 > 5 MiB）→ {key, session_id?, part_size,
 *                                                             total_parts}（只有 key 是秒传）
 *   GET  /uploads/multipart/sessions/{id}                     续传：{session:{status 0 进行中 / 1 已完成 / 2 已中止,part_size,
 *                                                             total_parts,uploaded_parts:{"n":"etag"}}}
 *   POST /uploads/multipart/sessions/{id}/parts/signature     {part_number} → {signature}
 *   POST /uploads/multipart/sessions/{id}/parts/commit        {part_number, etag}（只为续传记账，失败不影响）
 *   POST /uploads/multipart/sessions/{id}/complete            {parts:[{part_number,etag}…]}（幂等）
 *   POST /uploads/multipart/sessions/{id}/abort               用户取消时（已结束的也回成功）
 *   POST /rooms/{room}/messages/attachments/commit            {key, hash_value, hash_alg:2, file_size}（必须：发消息时服务端
 *                                                             核对每个 key 都已提交，否则 400；分片 complete 之后也要）
 *   GET  /system/upload-policy                                {max_attachments_per_message（<0 不限）,max_total_size_mb（<=0 不限）,
 *                                                             max_size_mb_by_part_type{image,video,audio,file},
 *                                                             mime_by_part_type{image,video,audio,file:[mime…]}（服务端按类型
 *                                                             精确匹配、不分大小写；某类型缺键即该类型一律不收带 mime 的），
 *                                                             audio_only{enabled,force_single_attachment,allow_text}}：上传前预检
 *   缩略图：同一签名接口 {part_type:"image",purpose:"thumbnail",filename:"thumbnail.jpg",content_type:"image/jpeg",
 *          file_size（1 B–1 MiB）,hash_value,hash_alg:2}，PUT、commit 同上；发消息时 image 部件带 thumbnail_key。
 *          只在运行模式为持久化 + 明文时可用（否则服务端 400）。
 *   GET  /rooms/{room}/messages/attachments/download?key=&expires_in_seconds=600 → {download_url}（预签名 GET，不带鉴权头）
 *   错误体 {code,message}；上传相关的大小、类型、参数错误为 400 / 42201。
 *
 * 规则（参数取 iOS ChatDetailController.upload / MultipartUploader / ImageCompressor）：
 *   - 每个文件：图片先压缩（imgcodec.h；“原图”不压缩）→ SHA-256 与大小 → 大于 8 MiB 走分片（并发 3、单片重试 3 次，
 *     分片大小以服务端 part_size 为准、超过 32 MiB 判计划不合法）否则单次 PUT → commit。全部完成后按 attachments 交给发送管线
 *     （同一个 local_id、同一个请求号），之后的三态、重发、丢弃都归发送管线。
 *   - 类型：扩展名查内置表得 mime（查不到不发 content_type，服务端此时不校验类型）；mime 前缀 image/ video/ audio/ 定类型，
 *     其余 file。策略里有 mime_by_part_type 时按它预检：带 mime 而不在该类型名单里的，本地以 reason "mime_not_allowed"
 *     失败（不上传）。语音按策略 audio_only：enabled 时，force_single_attachment 要求只有这一个附件、allow_text 为 false
 *     要求没有正文，不满足的音频按 file 发且不发 mime（file 名单不含音频）；enabled 为 false 时音频照 audio 发。
 *     策略没取到时按默认值（enabled、force_single、不许正文）。服务端当前把 audio_only 锁在默认值，发消息时另有写死的
 *     “含语音的消息只能有这一个部件”（handlers/message.rs normalize_message_parts）。
 *   - 缩略图（同 iOS ChatDetailController.upload）：运行模式允许时，每个 image 附件在主文件之前先传一张缩略图
 *     （imgcodec cc_imgc_thumbnail_file：480 / 0.7 JPEG），提交后发消息时带 thumbnail_key；生成不了（格式不认识、平台没有
 *     编解码）就不带；签名 / 上传 / 提交失败则整个上传失败（stage "thumbnail"），重发时重新生成。视频首帧缩略图与语音 / 视频时长由平台层回调给出（cc_media_set_probe，T095）。
 *   - 待发行在上传期间就出现在时间线（delivery SENDING，失败 FAILED），附件带 "local_path"（本机文件，界面可直接显示）、
 *     key 为空串；进度经 CC_EV_UPLOAD_PROGRESS（按 100 ms 节流，完成时一定报一次）。
 *   - 失败：待发行转 FAILED，原请求以 CC_EV_FAILED 结束；已上传完的文件与分片会话保留，cc_send_retry 时跳过已完成的文件、
 *     分片按会话查询续传（会话已失效则重新开始）。
 *   - 取消：cc_cancel（原请求）停止上传、中止服务端分片会话，待发行转 FAILED（重发时分片从头来）；cc_send_discard 停止、中止
 *     会话并删除待发行。上传完成、交接命令还排着时（UP_DONE）：cc_cancel 让交接转 FAILED（可重发），cc_send_discard
 *     让交接改为丢弃，都不再交给发送管线。退出登录、会话结束、换账号：全部作废（不中止服务端会话：令牌已无效，服务端
 *     6 小时后清理），压缩出的临时文件删除。
 *   - 持久化（账号数据为持久化模式时）：上传待发行连同 "_upload":{"original"} 写进消息日志与待发索引（同发送管线的
 *     待发行，键为 local_id）；交给发送管线后由它用同一 local_id 覆盖（带 "_send"）。重启或重新登录同一账号后
 *     cc_at_restore 把它恢复成 FAILED：重发时从头准备、上传（分片会话与已上传的对象不记，服务端会按哈希秒传）；
 *     本机文件不在了（被删、移走、变成目录）重发以 CC_EV_FAILED 结束，reason "file_missing"、file_index 为第几个，
 *     待发行仍是 FAILED，可丢弃。非持久化模式不落盘，同之前只在内存。
 *   - 请求的结束语义：每个上传 / 下载请求恰好一个终态事件（DONE 或 CC_EV_FAILED）。作废（换账号、退出）时还没结束的上传
 *     与下载请求（含排着的丢弃请求）一律以 CC_EV_FAILED（CC_FAIL_CANCELLED、CC_ERR_ABORTED）结束，作废之后不再推进度；
 *     任务跑完时发现会话已变（reset 还没执行到）同样按作废处理，不发旧账号的状态与行；下载已改名到最终路径才发现作废的，
 *     删掉落地的文件。核心销毁（cc_at_stop）不保证终态事件：没开始的任务直接释放，事件队列随核心一起销毁。
 *   - 会话校验：每次服务端调用前后都核对账号会话没变（call_json）；调用进行中换账号时，那一次请求仍可能用旧令牌发出
 *     （窗口在 h.call 内部，结果会被丢弃，按作废处理）。
 *   - 来源文件：重发前核对大小与修改时间，变了的文件重新准备（压缩、哈希、上传），旧分片会话中止。
 *   - 下载：先换签名地址再下到 <目标>.chatly-part（核心专属后缀，不碰用户自己的 .part），完成后校验大小并改名；
 *     地址过期（401/403/410）重新换地址续传（最多 2 次）；失败时临时文件与 ETag 记在内存，同一附件再下时续传（If-Range
 *     保证服务端文件没变；另存为与下载目录的记录分开，另存为只给同一路径用）；取消、作废删除临时文件。
 *     目标：另存为路径原样使用（覆盖）；否则下载目录（偏好 download_dir，空为系统下载目录）+ 附件名（去掉路径与非法字符、
 *     避开 Windows 保留名），已存在、正被别的下载占用或临时文件还在被写时加序号 "名 (1).扩展名"；超过 CC_AT_PART_STALE_S
 *     没写过、本进程也没在用的临时文件算崩溃残留，可以覆盖；续传记录记下临时文件的大小与修改时间（按秒），续传前不一致
 *     （被另一个实例当残留复用过）就不拼接：下载目录换名字从头下、不碰它，另存为从头下。下载目录的最终改名不覆盖（改名时
 *     目标刚被别人建出来就换下一个序号；卷不支持原子的不覆盖改名时退回“先查目标在不在再改名”，非原子）。文件读写都不持
 *     模块锁；因此删临时文件与别的下载占用同名之间有极小窗口（同一附件同时下到同一名字才会碰到）。
 *
 * 线程：公开接口在界面线程（任意线程安全）；上传与下载在本模块的工作线程（最多 CC_AT_THREADS 个）；
 * 时间线待发行、交给发送管线都在核心后台线程（内部命令 CC_AT_CMD_*）。 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "api.h"
#include "chatly_core.h"
#include "net.h"

struct cc_tl;
struct cc_db;

enum {
    CC_AT_CMD_ROWS = 230, /* 内部（req 0）：a = room，上传待发行变了，重发布该会话的时间线 */
    CC_AT_CMD_SEND = 231, /* 内部（req = 原请求）：a = room，b = local_id，上传完成，交给发送管线 */
};
#define CC_AT_CMD_FIRST 230
#define CC_AT_CMD_LAST 239

#define CC_AT_THREADS 3
#define CC_AT_BG_MAX 2 /* 后台（自动）下载同时进行的上限：留一个线程给上传与手动下载 */
/* 后台（自动）下载未结束的总量上限（进行中 + 排队）：每个会话每次补下载最多排 40 个，收到新消息还会继续排，慢网下不设上限
 * 会无限堆积（每项占一个任务与一个请求号）。满了再排的 cc_at_download_ex 返回 0（自动下载只是缓存预热，丢掉不影响功能，
 * 之后打开会话时的补下载会再排）。取保守值 64 = 同时进行上限的 32 倍、约两个会话的补下载量。 */
#define CC_AT_BG_QUEUE_MAX 64
#define CC_AT_MULTIPART_THRESHOLD ((uint64_t)8 << 20) /* 严格大于才分片（iOS thresholdBytes） */
#define CC_AT_PART_MAX ((uint64_t)32 << 20)          /* 服务端给的分片大于它判计划不合法（iOS maxPartBytes） */
#define CC_AT_PROGRESS_MS 100
#define CC_AT_URL_REFRESH 2                          /* 下载地址过期后最多重新换几次 */
#define CC_AT_RESUME_MAX 16                          /* 记住的可续传下载 */
#define CC_AT_DOWNLOAD_EXPIRES 600
#define CC_AT_PART_SUFFIX ".chatly-part"             /* 下载临时文件后缀（核心专属，不碰用户自己的 .part） */
#define CC_AT_PART_STALE_S 600                       /* 没人用、这么久没写过的临时文件算崩溃残留，可以覆盖 */

typedef struct cc_at cc_at;

typedef struct {
    void *ctx;
    /* 带令牌的请求（任意线程；期间会话变了按取消失败） */
    int (*call)(void *ctx, const cc_api_req *q, cc_api_result *r);
    cc_net *net;
    /* 当前会话代次（未登录 0）与本人信息（me 可为 NULL）。任意线程。 */
    uint64_t (*session)(void *ctx, cc_session_info *me);
    void (*emit)(void *ctx, uint32_t kind, cc_req req, int32_t code, char *message, char *payload);
    void (*emit_fail)(void *ctx, cc_req req, const cc_api_result *r);
    void (*fail_local)(void *ctx, cc_req req, int fail, int code, const char *msg);
    /* 排一条内部命令到核心后台线程（a、b 复制）。 */
    bool (*enqueue)(void *ctx, int kind, cc_req req, const char *a, const char *b, uint64_t sess);
    /* 后台线程：交给发送管线（cc_send_run CC_SEND_CMD_MESSAGE；input 为 cc_send_input_json 的结果）。 */
    void (*send)(void *ctx, cc_req req, const char *room, const char *local_id, const char *input, uint64_t sess);
    struct cc_tl *(*tl)(void *ctx); /* 后台线程；可为 NULL */
    /* 账号数据（后台线程；可为 NULL）：上传待发行落进待发索引，重启后恢复为 FAILED */
    struct cc_db *(*db)(void *ctx);
    /* 能否上传缩略图（运行模式为持久化 + 明文，同 iOS thumbnailRuntimeAllowed）：1 能，0 不能，-1 不知道（按不能）。
     * 可为 NULL（不传缩略图）。任意线程。 */
    int (*thumbs)(void *ctx);
    /* 运行模式能否上传附件（CC_SEND_OK / CC_SEND_DENY_*，见 cc_send_check）：每次上传（含重传）开始前核对，不允许时本地
     * 失败（stage prepare，reason e2ee_unsupported / runtime_unknown），不传任何文件。可为 NULL（不核对）。任意线程。 */
    int (*send_mode)(void *ctx);
    /* 账号临时目录（压缩图片放这里；退出时整个删掉）。没有返回 false。任意线程。 */
    bool (*tmp_dir)(void *ctx, char *out, size_t cap);
    /* 下载目录：偏好 download_dir，空为系统下载目录。没有返回 false。任意线程。 */
    bool (*download_dir)(void *ctx, char *out, size_t cap);
    cc_req (*new_req)(void *ctx);
    /* 会话末条的服务端时间（微秒，不知道为 0）；可为 NULL。上传待发行的时间至少比它晚 1 µs（同发送管线）。任意线程。 */
    int64_t (*room_lm)(void *ctx, const char *room);
    /* 贴纸原图（T034）：同步取到 dest（磁盘缓存 7 天，没有或过期再换签名下载；cc_img_fetch_file）。在上传线程上调用；
     * cancel 为这次上传的令牌。返回 CC_IMAGE_*，*code 为失败细节。可为 NULL（发贴纸以 sticker_fetch 失败）。 */
    int (*sticker_fetch)(void *ctx, const char *pack_id, const char *object_key, cc_net_cancel *cancel, const char *dest,
                         int32_t *code);
} cc_at_host;

cc_at *cc_at_new(const cc_at_host *h);
/* 语音 / 视频元数据与视频缩略图（T095，见 chatly_core.h cc_media_set_probe） */
void cc_at_set_media(cc_at *a, cc_media_probe_fn probe, cc_media_thumb_fn thumb, void *user);
/* 取消全部并等工作线程退出（核心销毁时，net 释放前）。可重复调用。 */
void cc_at_stop(cc_at *a);
void cc_at_free(cc_at *a);

/* ---- 界面线程 ---- */
/* 校验参数（room 合法、1–CC_ATTACH_MAX 个可读的普通文件）并开始上传；local_id 由调用方生成。参数不合法返回 0。 */
cc_req cc_at_send_files(cc_at *a, const char *room, const cc_send_files_in *in, const char *local_id, uint64_t sess);
/* 下载目标路径（含目录与文件名）的最大字节数；超过的 cc_at_download 不受理，自动下载排队时先按它检查并记日志 */
#define CC_AT_DEST_MAX 1000
cc_req cc_at_download(cc_at *a, const cc_download_in *in, uint64_t sess);
/* background 为 true：自动下载，同时进行的不超过 CC_AT_BG_MAX，其余排队（排队中被取消的不下）；未结束的总数达到
 * CC_AT_BG_QUEUE_MAX 时不受理（返回 0）。 */
cc_req cc_at_download_ex(cc_at *a, const cc_download_in *in, uint64_t sess, bool background);
/* 这个附件（room + key）已有未结束的下载（排队或进行中；已取消但还没出队的不算）。 */
bool cc_at_download_active(cc_at *a, const char *room, const char *key);
/* 取消该会话所有未结束的后台下载（排队与进行中），返回取消的个数。 */
int cc_at_cancel_background(cc_at *a, const char *room);
/* 取消所有会话的未结束后台下载（清理缓存前用，避免排队的下载轮到时目录已被删），返回取消的个数。 */
int cc_at_cancel_all_background(cc_at *a);

/* 发贴纸（T034）：走同一条上传链（原样上传、不压缩，图片带缩略图），附件带 "extra":{"sticker":{"pack_id","item_id"}}。
 * 原图在上传线程上取到账号临时目录 <tmp>/<local_id>-sticker.img（取到前待发行的 local_path 指向它但文件还不在），
 * 待发行交给发送管线、丢弃或作废时删掉。参数不合法返回 0。 */
typedef struct {
    const char *pack_id, *item_id;
    const char *object_key;        /* 原图对象键（cc_stk_item_key） */
    const char *quoted_message_id; /* 可为 NULL */
} cc_at_sticker_in;
cc_req cc_at_send_sticker(cc_at *a, const char *room, const cc_at_sticker_in *in, const char *local_id, uint64_t sess);
/* 取消请求号为 req 的上传或下载。找到返回 true。 */
bool cc_at_cancel(cc_at *a, cc_req req);
/* 上传待发行是否归本模块（还没交给发送管线）。任意线程。 */
bool cc_at_owns(cc_at *a, const char *room, const char *local_id);

/* ---- 核心后台线程 ---- */
void cc_at_run(cc_at *a, int kind, cc_req req, const char *x, const char *y, uint64_t sess);
/* 重发 / 丢弃上传待发行：归本模块时处理并返回 true（结果事件用 req），否则 false（交给发送管线）。 */
bool cc_at_retry(cc_at *a, cc_req req, const char *room, const char *local_id, uint64_t sess);
bool cc_at_discard(cc_at *a, cc_req req, const char *room, const char *local_id, uint64_t sess);
/* 时间线装配：该会话的上传待发行（delivery 为 CC_DELIVERY_SENDING / FAILED）。 */
void cc_at_each_pending(cc_at *a, const char *room,
                        void (*fn)(void *u, const char *local_id, int delivery, int64_t sort_us, const char *json), void *u);
/* 退出、会话结束、换账号：全部作废（见文件头）。 */
void cc_at_reset(cc_at *a);
/* 账号数据打开后（后台线程）：待发索引里上次没传完的上传待发行（行里带 "_upload"、不带 "_send"）恢复为 FAILED，
 * 可重发（从头上传）、可丢弃；上次停在 SENDING 的改成 FAILED 落盘。返回恢复的条数。 */
size_t cc_at_restore(cc_at *a, struct cc_db *db, uint64_t sess);

/* ---- 任意线程 ---- */
/* 会话列表行：room 里晚于 after_us 的上传待发行中最新一条的 delivery 与 sort_us；没有返回 -1。json 非 NULL 时给出该行副本。 */
int cc_at_room_latest(cc_at *a, const char *room, int64_t after_us, int64_t *sort_us, char **json);

/* 系统下载目录（macOS / Linux：$HOME/Downloads；Windows：FOLDERID_Downloads）。拿不到返回 false。 */
bool cc_at_system_download_dir(char *out, size_t cap);

/* ---- 纯逻辑（导出供测试） ---- */
/* 扩展名（不分大小写，不含点）→ mime；不认识返回 NULL。 */
const char *cc_at_mime_of(const char *filename);
/* mime → "image" / "video" / "audio" / "file"（NULL 为 file）。 */
const char *cc_at_kind_of(const char *mime);
/* 文件名清理：去掉目录部分、控制字符与 Windows 非法字符（<>:"/\|?*，替换为 _），去掉首尾空白与结尾的点，
 * Windows 保留名（CON、NUL、COM1…）前加 _，最多 200 字节（不截断多字节字符，保留扩展名）；结果为空用 fallback。 */
void cc_at_safe_name(const char *name, const char *fallback, char *out, size_t cap);
/* 第 n 个候选名：n = 0 原名，n >= 1 为 "主名 (n).扩展名"。 */
void cc_at_numbered(const char *name, int n, char *out, size_t cap);

/* ---- 测试用 ---- */
typedef struct {
    int uploads, downloads; /* 进行中 + 排队 */
    int failed_uploads;     /* 停在 FAILED 的上传待发行 */
    int resumable;          /* 记住的可续传下载 */
    int threads;
    int dead;               /* 已作废、工作线程还没退出的任务（作废要即时中断在途传输） */
    int handed;             /* 上传完成、交接命令还没执行（UP_DONE） */
} cc_at_stats;
void cc_at_test_stats(cc_at *a, cc_at_stats *out);
/* 交接命令（CC_AT_CMD_SEND）执行前停住，直到关掉（核心后台线程会一起停住，期间不要发需要它的请求）。 */
void cc_at_test_hold_send(cc_at *a, bool on);
/* 分片门槛（字节；0 恢复默认 8 MiB）。进程内全局，只在没有上传时设置。 */
void cc_at_test_threshold(uint64_t bytes);
