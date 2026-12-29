/* WebSocket 帧编解码与握手计算（测试假服务端用，见 wsframe.h）。 */
#include "wsframe.h"

#include <stdio.h>
#include <string.h>

#include "../src/crypto.h"

#define WS_GUID "258EAFA5-E914-47DA-95CA-C5AB0DC85B11"

size_t cc_ws_write_header(uint8_t *out, int opcode, bool fin, uint64_t len, const uint8_t *mask) {
    size_t o = 0;
    out[o++] = (uint8_t)((fin ? 0x80 : 0) | (opcode & 0x0F));
    uint8_t mbit = mask ? 0x80 : 0;
    if (len <= 125) {
        out[o++] = (uint8_t)(mbit | len);
    } else if (len <= 0xFFFF) {
        out[o++] = (uint8_t)(mbit | 126);
        out[o++] = (uint8_t)(len >> 8);
        out[o++] = (uint8_t)len;
    } else {
        out[o++] = (uint8_t)(mbit | 127);
        for (int i = 7; i >= 0; i--) out[o++] = (uint8_t)(len >> (8 * i));
    }
    if (mask) {
        memcpy(out + o, mask, 4);
        o += 4;
    }
    return o;
}

void cc_ws_apply_mask(uint8_t *data, size_t n, const uint8_t mask[4], uint64_t offset) {
    for (size_t i = 0; i < n; i++) data[i] ^= mask[(offset + i) & 3];
}

int cc_ws_parse_header(const uint8_t *buf, size_t n, cc_ws_frame *f) {
    if (n < 2) return 0;
    if (buf[0] & 0x70) return CC_WS_BAD_FRAME; /* 未协商扩展，RSV1-3 必须为 0 */
    f->fin = (buf[0] & 0x80) != 0;
    f->opcode = buf[0] & 0x0F;
    switch (f->opcode) {
    case CC_WS_CONT: case CC_WS_TEXT: case CC_WS_BINARY: case CC_WS_CLOSE: case CC_WS_PING: case CC_WS_PONG: break;
    default: return CC_WS_BAD_FRAME;
    }
    f->masked = (buf[1] & 0x80) != 0;
    uint64_t len = buf[1] & 0x7F;
    size_t o = 2;
    if (len == 126) {
        if (n < 4) return 0;
        len = (uint64_t)buf[2] << 8 | buf[3];
        if (len < 126) return CC_WS_BAD_FRAME; /* 必须用最短编码 */
        o = 4;
    } else if (len == 127) {
        if (n < 10) return 0;
        len = 0;
        for (int i = 0; i < 8; i++) len = len << 8 | buf[2 + i];
        if (len >> 63) return CC_WS_BAD_FRAME;
        if (len <= 0xFFFF) return CC_WS_BAD_FRAME;
        o = 10;
    }
    if (f->opcode >= CC_WS_CLOSE && (!f->fin || len > 125)) return CC_WS_BAD_FRAME;
    if (f->masked) {
        if (n < o + 4) return 0;
        memcpy(f->mask, buf + o, 4);
        o += 4;
    }
    f->len = len;
    f->header_len = o;
    return (int)o;
}



int cc_ws_make_key(char out[25]) {
    uint8_t raw[16];
    if (cc_random_bytes(raw, sizeof raw) != 0) return -1;
    cc_base64_encode(raw, sizeof raw, out);
    return 0;
}

void cc_ws_accept_for_key(const char *key, char out[29]) {
    char buf[128];
    if (strlen(key) > sizeof buf - sizeof WS_GUID) { /* 合法 key 为 24 字符；过长不计算，保证不会匹配 */
        out[0] = 0;
        return;
    }
    int n = snprintf(buf, sizeof buf, "%s%s", key, WS_GUID);
    uint8_t digest[20];
    cc_sha1(buf, (size_t)n, digest);
    cc_base64_encode(digest, sizeof digest, out);
}
