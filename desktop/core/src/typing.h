/* 输入状态（022 D14，口径同 iOS ChatTyping.swift / Android ChatTyping.kt、TypingSignals.kt）。核心内部模块；公开接口见
 * chatly_core.h “输入状态”。
 *
 * 协议（服务端 api/src/websocket/mod.rs ClientEvent::Typing）：
 *   - 上行 {"type":"typing","room_id","is_typing"}：连接须已订阅该房间；同连接同房间同状态 1200 ms 内重复帧被丢弃；
 *   - 下行 typing_update {room_id,user_id,is_typing,expires_in_ms}，true 时 6000；服务端不按隐私开关过滤，输入状态不排队、不补拉。
 * 上报（本人输入）：输入框变化（非空白）发 true，同会话 3 s 节流；最后一次输入 5 s 后、发送、清空（含纯空白）、离开 / 切换
 *   会话（先给旧会话发）、重连就绪、退出登录、隐私开关关闭（途中关闭补发一次）时发 false。开关关闭时不发 true。
 * 显示（他人输入）：按房间维护“谁在输入 + 过期时间”（expires_in_ms 缺省 6 s、上限 15 s、≤ 0 按缺省），忽略本人，false 立即移除，
 *   到期由本模块的定时线程清除；会话结束、重连后全部作废（不补拉）。
 * 线程：所有函数任意线程可调；send 在内部锁内调用（保证 true / false 的先后），changed 在锁外调用，回调须不阻塞、
 * 不得回调本模块。时间由调用方以 now_ms（单调毫秒）传入，便于测试；定时线程用 cc_now_ms()。 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct cc_typing cc_typing;

#define CC_TYPING_THROTTLE_MS 3000 /* 持续输入时 true 的最小重发间隔 */
#define CC_TYPING_IDLE_MS 5000     /* 最后一次输入后多久自动发 false */
#define CC_TYPING_TTL_DEFAULT_MS 6000
#define CC_TYPING_TTL_MAX_MS 15000
#define CC_TYPING_MAX_ENTRIES 256 /* 同时记录的输入者上限（超出丢弃最早到期的） */
#define CC_TYPING_ID_MAX 64       /* 用户 / 房间 ID（含结尾 0） */

typedef struct {
    void *ctx;
    /* 上行一条输入状态（错误忽略：输入状态不重发）。在内部锁内调用，不得回调本模块 */
    void (*send)(void *ctx, const char *room_id, bool typing);
    /* 显示的输入者集合变了（锁外）；可为 NULL */
    void (*changed)(void *ctx);
    /* 本人用户 ID（写入 uid，cap 字节）；没有登录写空串。可为 NULL（不过滤本人） */
    void (*self_id)(void *ctx, char *uid, size_t cap);
} cc_typing_host;

/* start_timer 为 false 时不建定时线程（测试：由调用方驱动 cc_typing_tick）。内存不足返回 NULL。 */
cc_typing *cc_typing_new(const cc_typing_host *host, bool start_timer);
void cc_typing_free(cc_typing *t);

/* ---- 上报 ---- */
/* 隐私开关：关闭时 cc_typing_input 不发 true；已宣告“正在输入”的补发一次 false。默认开。 */
void cc_typing_set_enabled(cc_typing *t, bool enabled);
/* 输入框文本变化：has_text 为文本是否含非空白字符。room_id 为空忽略。 */
void cc_typing_input(cc_typing *t, const char *room_id, bool has_text, uint64_t now_ms);
/* 收尾：room_id 为 NULL 时无论哪个会话（发送、离开、退出登录），否则只在它是活动会话时。未宣告过的什么都不发。 */
void cc_typing_stop(cc_typing *t, const char *room_id);
/* 连接重新就绪（重连）：活动会话补发 false 并结束，所有人的输入状态作废。 */
void cc_typing_reconnected(cc_typing *t);
/* 会话结束 / 换账号：丢弃全部状态，不发任何东西 */
void cc_typing_reset(cc_typing *t);

/* ---- 显示 ---- */
/* 处理 typing_update 原文；返回显示集合是否变化（变化时已回调 changed）。本人、字段缺失的忽略 */
bool cc_typing_on_event(cc_typing *t, const char *text, size_t len, uint64_t now_ms);
/* 推进时间：清除到期的输入者、触发空闲 false。返回显示集合是否变化（不回调 changed；定时线程自己回调） */
bool cc_typing_tick(cc_typing *t, uint64_t now_ms);
/* 某房间是否有人在输入（按 now_ms 判断过期，不改状态）；room_id 不区分大小写 */
bool cc_typing_active(cc_typing *t, const char *room_id, uint64_t now_ms);
/* 复制某房间正在输入的用户 ID（小写，按开始输入的先后，最多 n 个）；返回总人数 */
size_t cc_typing_users(cc_typing *t, const char *room_id, uint64_t now_ms, char (*out)[CC_TYPING_ID_MAX], size_t n);
/* 测试用：当前已宣告的上报会话，没有为空串 */
void cc_typing_test_active_room(cc_typing *t, char *out, size_t cap);
