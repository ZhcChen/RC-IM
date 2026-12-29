/* 单个请求的取消令牌（见 net.h，022 T070）。平台无关：进行中的请求登记一个“怎么取消我”的回调，fire 时在锁内调用。 */
#include <stdlib.h>

#include "net.h"
#include "thread.h"

struct cc_net_cancel {
    cc_mutex mu;
    bool fired;
    void (*fn)(void *ctx);
    void *ctx;
};

cc_net_cancel *cc_net_cancel_new(void) {
    cc_net_cancel *c = calloc(1, sizeof *c);
    if (c) cc_mutex_init(&c->mu);
    return c;
}

void cc_net_cancel_free(cc_net_cancel *c) {
    if (!c) return;
    cc_mutex_destroy(&c->mu);
    free(c);
}

void cc_net_cancel_fire(cc_net_cancel *c) {
    if (!c) return;
    cc_mutex_lock(&c->mu);
    if (!c->fired) {
        c->fired = true;
        if (c->fn) c->fn(c->ctx);
    }
    cc_mutex_unlock(&c->mu);
}

bool cc_net_cancel_fired(cc_net_cancel *c) {
    if (!c) return false;
    cc_mutex_lock(&c->mu);
    bool f = c->fired;
    cc_mutex_unlock(&c->mu);
    return f;
}

bool cc_net_cancel_bind(cc_net_cancel *c, void (*fn)(void *ctx), void *ctx) {
    if (!c) return true;
    cc_mutex_lock(&c->mu);
    bool ok = !c->fired;
    if (ok) {
        c->fn = fn;
        c->ctx = ctx;
    }
    cc_mutex_unlock(&c->mu);
    return ok;
}

void cc_net_cancel_unbind(cc_net_cancel *c) {
    if (!c) return;
    cc_mutex_lock(&c->mu);
    c->fn = NULL;
    c->ctx = NULL;
    cc_mutex_unlock(&c->mu);
}
