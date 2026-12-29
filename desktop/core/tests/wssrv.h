/* 可编排的环回 WebSocket 假服务端（022 T076）：每个连接一个线程，由测试提供的处理函数逐步“演”服务端行为
 * （拒绝握手、推事件、发恶意帧、关闭码、断开、不回心跳）。只给 WebSocket 会话用例用。 */
#pragma once
#include <stdbool.h>
#include <stddef.h>

typedef struct wssrv wssrv;
typedef struct wsconn wsconn;

/* idx 为连接序号（从 0 开始）；head 为握手请求头（含请求行）。处理函数返回后服务端关闭套接字（不发关闭帧）。
 * 在连接自己的线程里调用，可能与别的连接并发。 */
typedef void (*wssrv_fn)(void *user, int idx, const char *head, wsconn *c);

wssrv *wssrv_start(wssrv_fn fn, void *user, int *port);
/* 停止：已在运行的处理函数里 wsc_recv 立即返回 -1、wsc_stopped 为真；等全部连接线程结束 */
void wssrv_stop(wssrv *s);
int wssrv_conns(wssrv *s); /* 已接受的连接数 */

/* 回 HTTP 状态（不升级）后返回 */
int wsc_reject(wsconn *c, int status);
/* 回 101 完成握手 */
int wsc_accept(wsconn *c);
int wsc_send_text(wsconn *c, const char *s);
int wsc_send_frame(wsconn *c, int opcode, bool fin, const void *data, size_t n, const unsigned char *mask);
int wsc_send_raw(wsconn *c, const void *data, size_t n);
int wsc_close(wsconn *c, int code, const char *reason);
/* 等下一条客户端文本消息（顺手回 ping 的 pong，忽略 pong）：1 收到（buf 以 0 结尾），0 超时，-1 断开、关闭帧或服务端停止。
 * 收到关闭帧时记下码（wsc_peer_close）。 */
int wsc_recv(wsconn *c, char *buf, size_t cap, int timeout_ms);
int wsc_peer_close(wsconn *c);
bool wsc_stopped(wsconn *c);
/* 在 ms 毫秒内一直读，直到收到包含 needle 的文本（1）、超时（0）或断开（-1）；其余消息丢弃 */
int wsc_wait_text(wsconn *c, const char *needle, char *buf, size_t cap, int ms);
