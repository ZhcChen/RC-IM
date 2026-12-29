/* 网络层空实现：macOS 与 Windows 之外的平台只保证核心能编译和跑离线单测（022 T098，Linux 不是交付平台）。 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "chatly_core.h"
#include "net.h"

struct cc_net {
    int unused;
};

const char *cc_net_backend(void) { return "无"; }

cc_net *cc_net_create(const cc_net_config *cfg, char *err, size_t errcap) {
    (void)cfg;
    cc_net *n = calloc(1, sizeof *n);
    if (!n && err && errcap) snprintf(err, errcap, "内存不足");
    return n;
}

int cc_net_set_proxy(cc_net *n, cc_proxy_mode mode, const char *host, int port, char *err, size_t errcap) {
    (void)mode;
    (void)host;
    (void)port;
    (void)err;
    (void)errcap;
    return n ? 0 : CC_ERR_INVALID;
}

void cc_net_abort_all(cc_net *n) { (void)n; }
void cc_net_destroy(cc_net *n) { free(n); }

int cc_net_http(cc_net *n, const cc_net_req *req, cc_net_resp *resp) {
    (void)n;
    (void)req;
    memset(resp, 0, sizeof *resp);
    resp->body = calloc(1, 1);
    snprintf(resp->error, sizeof resp->error, "本平台没有网络实现");
    return CC_ERR_NETWORK;
}

void cc_net_resp_free(cc_net_resp *resp) {
    if (!resp) return;
    free(resp->body);
    resp->body = NULL;
    resp->len = 0;
    free(resp->head);
    resp->head = NULL;
}

int cc_net_ws_connect(cc_net *n, const char *url, const char *const *headers, int timeout_ms, size_t max_message,
                      cc_net_ws **out, int *http_status, char *err, size_t errcap) {
    (void)n; (void)url; (void)headers; (void)timeout_ms; (void)max_message;
    *out = NULL;
    if (http_status) *http_status = 0;
    if (err && errcap) snprintf(err, errcap, "本平台没有网络实现");
    return CC_ERR_NETWORK;
}

int cc_net_ws_send(cc_net_ws *ws, bool binary, const void *data, size_t len) {
    (void)ws; (void)binary; (void)data; (void)len;
    return CC_ERR_CLOSED;
}

int cc_net_ws_recv(cc_net_ws *ws, int timeout_ms, cc_net_ws_msg *msg) {
    (void)ws; (void)timeout_ms;
    memset(msg, 0, sizeof *msg);
    return CC_ERR_CLOSED;
}

int cc_net_ws_close(cc_net_ws *ws, uint16_t code, int wait_ms, uint16_t *peer_code) {
    (void)ws; (void)code; (void)wait_ms; (void)peer_code;
    return CC_ERR_CLOSED;
}

void cc_net_ws_free(cc_net_ws *ws) { (void)ws; }
