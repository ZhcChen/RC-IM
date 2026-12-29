/* WebSocket 帧编解码与握手计算（RFC 6455），只给测试假服务端用：客户端协议由系统网络栈实现（022 T098）。 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum {
    CC_WS_CONT = 0x0,
    CC_WS_TEXT = 0x1,
    CC_WS_BINARY = 0x2,
    CC_WS_CLOSE = 0x8,
    CC_WS_PING = 0x9,
    CC_WS_PONG = 0xA,
};

#define CC_WS_BAD_FRAME (-4)

typedef struct {
    bool fin;
    int opcode;
    bool masked;
    uint8_t mask[4];
    uint64_t len;       /* 负载长度 */
    size_t header_len;  /* 帧头长度（含掩码键） */
} cc_ws_frame;

/* 写帧头到 out（至少 14 字节）；mask 为 NULL 表示不加掩码（服务端帧）。返回帧头长度。 */
size_t cc_ws_write_header(uint8_t *out, int opcode, bool fin, uint64_t len, const uint8_t *mask);
/* 对 data 做（反）掩码；offset 是 data 在整个负载中的起始位置。 */
void cc_ws_apply_mask(uint8_t *data, size_t n, const uint8_t mask[4], uint64_t offset);
/* 解析帧头：返回 0 表示数据不足，>0 为帧头长度，CC_WS_BAD_FRAME 为协议错误（保留位、未知操作码、控制帧过长或分片、非最短长度编码）。 */
int cc_ws_parse_header(const uint8_t *buf, size_t n, cc_ws_frame *f);
/* 生成随机 Sec-WebSocket-Key（24 字符）。 */
int cc_ws_make_key(char out[25]);
/* 由 key 计算 Sec-WebSocket-Accept（28 字符）。 */
void cc_ws_accept_for_key(const char *key, char out[29]);
