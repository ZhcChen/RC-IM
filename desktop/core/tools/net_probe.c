/* 网络连通探针（命令行，不开窗口）：经核心命令队列各做一次 HTTPS GET 与 WSS 往返，打印结果。
 * 用法：core_net_probe <https 地址> <wss 地址> [代理模式]
 * 例：core_net_probe https://redcode-im-api.imchatly.com/healthz wss://redcode-im-api.imchatly.com/ws
 * 代理模式（022 T071）：auto（默认，跟随系统）、direct，或 HTTP 代理 host:port（经偏好接口在运行中切换，与界面改设置同一路径）。
 * 两项都成功（HTTP 2xx；WSS 收到服务端的应用层回复）时退出码 0。 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../include/chatly_core.h"
#include "../src/thread.h"

static cc_mutex mu;
static cc_cond cv;
static int wakes;

static void on_wake(void *p) {
    (void)p;
    cc_mutex_lock(&mu);
    wakes++;
    cc_cond_broadcast(&cv);
    cc_mutex_unlock(&mu);
}

int main(int argc, char **argv) {
    if (argc != 3 && argc != 4) {
        fprintf(stderr, "用法：%s <https 地址> <wss 地址> [auto|direct|host:port]\n", argv[0]);
        return 2;
    }
    printf("%s\n", cc_version());
    cc_mutex_init(&mu);
    cc_cond_init(&cv);
    cc_config cfg;
    memset(&cfg, 0, sizeof cfg);
    cfg.platform = "probe";
    cfg.wake = on_wake;
    cc_core *c = cc_core_create(&cfg);
    if (!c) {
        fprintf(stderr, "核心创建失败：%s\n", cc_last_error());
        return 1;
    }
    if (argc == 4 && strcmp(argv[3], "auto") != 0) {
        cc_app_prefs ap;
        cc_prefs_get(c, &ap);
        const char *colon = strrchr(argv[3], ':');
        if (strcmp(argv[3], "direct") == 0) {
            ap.proxy_mode = CC_PROXY_MODE_DIRECT;
        } else if (colon && colon > argv[3] && (size_t)(colon - argv[3]) < sizeof ap.proxy_host) {
            ap.proxy_mode = CC_PROXY_MODE_MANUAL;
            memcpy(ap.proxy_host, argv[3], (size_t)(colon - argv[3]));
            ap.proxy_host[colon - argv[3]] = 0;
            ap.proxy_port = atoi(colon + 1);
        } else {
            fprintf(stderr, "代理参数应为 auto、direct 或 host:port：%s\n", argv[3]);
            cc_core_destroy(c);
            return 2;
        }
        int rc = cc_prefs_set(c, &ap);
        printf("代理：%s（设置结果 %d）\n", argv[3], rc);
        if (rc != 0) {
            cc_core_destroy(c);
            return 2;
        }
    }
    uint64_t t0 = cc_now_ms();
    cc_req http = cc_diag_http_get(c, argv[1]);
    cc_req ws = cc_diag_ws_echo(c, argv[2], "{\"type\":\"ping\"}");
    int done = 0, ok = 0;
    while (done < 2 && cc_now_ms() - t0 < 40000) {
        const cc_event *ev = NULL;
        size_t n = cc_events_poll(c, &ev);
        for (size_t i = 0; i < n; i++) {
            if (ev[i].req == 0) continue; /* 偏好变更等不对应请求的事件 */
            const char *what = ev[i].req == http ? "HTTPS" : ev[i].req == ws ? "WSS" : "?";
            printf("%s %s code=%d %s%s\n", what, ev[i].kind == CC_EV_DONE ? "完成" : "失败", ev[i].code,
                   ev[i].message, ev[i].payload_json);
            done++;
            if (ev[i].kind != CC_EV_DONE) continue;
            if (ev[i].req == http && ev[i].code >= 200 && ev[i].code < 300) ok++;
            /* 成功 = 收到服务端的应用层回复（系统网络栈没有控制帧 ping 接口）。关闭握手只展示不判定：
             * 生产 API 收到关闭帧后直接断开、不回关闭帧，属服务端行为；macOS 上系统栈也区分不了（见 net.h） */
            if (ev[i].req == ws && !strstr(ev[i].payload_json, "\"first_text\":null")) ok++;
        }
        if (n) continue;
        cc_mutex_lock(&mu);
        int before = wakes;
        if (wakes == before) cc_cond_timedwait(&cv, &mu, 200);
        cc_mutex_unlock(&mu);
    }
    cc_core_destroy(c);
    printf("结果：%d/2 成功，用时 %llu ms\n", ok, (unsigned long long)(cc_now_ms() - t0));
    return ok == 2 ? 0 : 1;
}
