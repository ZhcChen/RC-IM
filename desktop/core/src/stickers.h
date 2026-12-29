/* 贴纸包（022 T034 核心部分）：我的贴纸包列表、可添加的包、搜索、添加 / 移除。核心内部模块；公开接口见 chatly_core.h
 * “贴纸包”。发贴纸（下载原图 → 原样上传 → 按图片发、带 extra.sticker）在 attach.c / send.c，本模块只提供原图对象键。
 *
 * 服务端（读 api/src 核对：routes.rs 贴纸用户 API、handlers/emoji_pack.rs、services/sticker_message.rs）：
 *   - GET /emoji-packs/my：[{"pack":EmojiPack,"items":[EmojiItem]}]，不分页，只含已启用且本人已添加的包（直接 Json，无信封）。
 *     EmojiPack {"id","name","icon_url"?,"icon_object_key"?,"description"?,"is_active","pack_type"(0 单个 / 1 贴纸包),
 *     "parent_id"?,"created_at","updated_at"}；EmojiItem {"id","pack_id","image_url","image_object_key"?,"name"?,"sort_order",
 *     "created_at"}，没有宽高、mime、大小。
 *   - GET /emoji-packs/available：[EmojiPack]（全部启用的包）；GET /emoji-packs/search?keyword=：[EmojiPack]（关键字缺 400，
 *     空白回 []）。
 *   - POST /emoji-packs/{id}/add：{"success","message"}；包不存在 404，未启用 400 42201。重复添加服务端幂等。
 *   - DELETE /emoji-packs/{id}/remove：{"success","message"}；没添加过 404。
 *   - GET /emoji-packs/download-url?object_key=&expires_in_seconds=（60–86400，默认 3600）：{"success","message","download_url"}；
 *     只认 emoji-items/、emoji-packs/ 前缀（否则 400），本人无权访问 404。图片在私有桶，只能经它换签名地址。
 *   - WS 没有贴纸包事件：本机增删后自己重拉；实时连接重连后加载过的重拉（别的设备可能改过）。
 *
 * 缓存（同 iOS MyStickersController：每次进面板拉一次；桌面端另把上次结果存账号目录，登录后先显示）：
 *   - 我的贴纸包：内存 + 账号目录 stickers.dat（{"v":1,"loaded_at_ms","truncated","packs":[规范化后的包]}）；登录后先载入
 *     （source cache），cc_sticker_packs_load 拉服务端整表替换并写回（source server）。添加成功后重拉；移除成功后先就地删掉再
 *     重拉。退出、会话结束、换账号：内存丢掉（stickers.dat 跟着账号目录；手动退出的缓存清理一并删除）。
 *   - 超过上限（包 STK_PACKS_MAX、贴纸合计 STK_ITEMS_MAX）只留前面的，读接口与事件带 "truncated":true。
 *   - 对象键：image_object_key 去空白；没有时从 image_url 的路径里按 emoji-items/、emoji-packs/ 前缀推出（同 iOS
 *     EmojiObjectKeyResolver，先百分号解码，前缀须在路径分段边界）；都推不出的贴纸 image_object_key 为 null（界面显示占位，
 *     不能发送）。 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "../include/chatly_core.h"
#include "api.h"

typedef struct cc_stk cc_stk;
struct cc_db;

enum {
    CC_STK_CMD_MY = 300,        /* 公开或内部（req 0）：拉我的贴纸包 */
    CC_STK_CMD_AVAILABLE = 301, /* 公开 */
    CC_STK_CMD_SEARCH = 302,    /* 公开：a = 关键字（已去空白、非空） */
    CC_STK_CMD_ADD = 303,       /* 公开：a = pack_id */
    CC_STK_CMD_REMOVE = 304,    /* 公开：a = pack_id */
    CC_STK_CMD_RELOAD = 305,    /* 内部（req 0）：实时连接重连后，加载过的重拉 */
    CC_STK_CMD_LAST = 309,
};

#define STK_PACKS_MAX 200
#define STK_ITEMS_MAX 10000
#define STK_KEY_MAX 1024
#define STK_ID_MAX 128

typedef struct {
    void *ctx;
    int (*call)(void *ctx, const cc_api_req *q, cc_api_result *r);
    uint64_t (*session)(void *ctx, char *uid, size_t cap);
    void (*emit)(void *ctx, uint32_t kind, cc_req req, int32_t code, char *message, char *payload);
    void (*emit_fail)(void *ctx, cc_req req, const cc_api_result *r, const char *extra);
    void (*fail_local)(void *ctx, cc_req req, int fail, int code, const char *msg);
    bool (*enqueue)(void *ctx, int kind, const char *a, int code, uint64_t sess);
    struct cc_db *(*db)(void *ctx); /* 当前账号数据（未登录 NULL）：stickers.dat */
} cc_stk_host;

cc_stk *cc_stk_new(const cc_stk_host *h);
void cc_stk_free(cc_stk *s);

/* ---- 后台线程 ---- */
void cc_stk_run(cc_stk *s, int kind, cc_req req, const char *a, uint64_t sess, cc_net_cancel *cancel);
/* 登录（账号数据已打开）后：载入 stickers.dat */
void cc_stk_on_login(cc_stk *s, uint64_t sess);
/* 退出、会话结束、换账号：丢掉内存 */
void cc_stk_reset(cc_stk *s);

/* ---- 任意线程 ---- */
bool cc_stk_loaded(cc_stk *s);
/* 读接口：{"source":"none"|"cache"|"server","loaded_at_ms":n,"truncated":b,"packs":[包…]}（规则见 chatly_core.h） */
int cc_stk_packs_get(cc_stk *s, char *buf, size_t cap);
/* 某贴纸的原图对象键（复制进 out）：0 找到；1 不在我的贴纸包里或没有对象键；CC_ERR_INVALID 参数不合法 */
int cc_stk_item_key(cc_stk *s, const char *pack_id, const char *item_id, char *out, size_t cap);

/* ---- 纯函数（测试用） ---- */
/* 对象键：image_object_key（去空白，非空即用）?? 从 image_url 推（见文件头）。成功写 out 返回 true。 */
bool cc_stk_object_key(const char *image_object_key, const char *image_url, char *out, size_t cap);
/* 服务端 /emoji-packs/my 的一项 → 规范化的包 JSON（malloc；不合法返回 NULL）。*items 为保留下来的贴纸数；
 * room_left 为还能放几个贴纸（超出部分丢掉并置 *trunc）。 */
char *cc_stk_norm_pack(const void *pack_with_items, size_t room_left, size_t *items, bool *trunc);
