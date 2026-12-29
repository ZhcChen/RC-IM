/* 假核心：订阅与兑换码（023）。只有夹具根上有 "subscription" 时启用（bridge_source.subscription 非 NULL）。
 *
 * 夹具 "subscription"：{"now_ms":当前时间毫秒（默认 2026-12-08）,
 *   "plans":[{"code","name","permanent","starts_at_ms","expires_at_ms"}],
 *   "codes":[{"code":"规范化后的码","plan_code","plan_name","days":0 为长期,"fail":"失败原因名（可选，如 exhausted / voided）","retry_after_s"}]}。
 * 兑换在 op_delay 秒后完成并推 CC_EV_REDEEM_RESULT，合同同真实核心：先按核心的规范化规则校验（不合法 invalid_format）；码不存在
 * not_found；夹具码带 fail 时按其失败；同一码第二次 already_redeemed；已长期拥有该套餐 already_permanent；成功时在已有套餐上顺延
 * （extended）或新增，并推 CC_EV_SUBSCRIPTIONS_CHANGED。 */
#include "fake_core_internal.h"

#define SB_PLANS 16
#define SB_CODES 16
typedef struct { char code[64], name[128]; bool permanent; int64_t starts, expires; } sb_plan;
typedef struct { char code[40], plan_code[64], plan_name[128], fail[24]; int days, retry; bool used; } sb_code;
struct fk_sub {
    int64_t now_ms;
    sb_plan plans[SB_PLANS];
    int np;
    sb_code codes[SB_CODES];
    int nc;
    struct { cc_req req; double at; char code[80]; } ops[8];
    int nops;
    int calls, last_reason;
};
static void copy(char *dst, size_t cap, const char *s) { snprintf(dst, cap, "%s", s ? s : ""); }

void fki_sub_parse(fake_core *fk, const jl_val *root) {
    const jl_val *o = jl_get(root, "subscription");
    if (!o || o->type != JL_OBJ) return;
    struct fk_sub *s = calloc(1, sizeof *s);
    if (!s) return;
    fk->sub = s;
    s->now_ms = (int64_t)jl_num(o, "now_ms", 1796688000000.0);
    const jl_val *ps = jl_get(o, "plans");
    for (size_t i = 0; i < jl_count(ps) && s->np < SB_PLANS; i++) {
        const jl_val *p = jl_at(ps, i);
        sb_plan *v = &s->plans[s->np++];
        copy(v->code, sizeof v->code, jl_str(p, "code"));
        copy(v->name, sizeof v->name, jl_str(p, "name"));
        v->permanent = jl_bool(p, "permanent", false);
        v->starts = (int64_t)jl_num(p, "starts_at_ms", 0);
        v->expires = (int64_t)jl_num(p, "expires_at_ms", 0);
    }
    const jl_val *cs = jl_get(o, "codes");
    for (size_t i = 0; i < jl_count(cs) && s->nc < SB_CODES; i++) {
        const jl_val *c = jl_at(cs, i);
        sb_code *v = &s->codes[s->nc++];
        copy(v->code, sizeof v->code, jl_str(c, "code"));
        copy(v->plan_code, sizeof v->plan_code, jl_str(c, "plan_code"));
        copy(v->plan_name, sizeof v->plan_name, jl_str(c, "plan_name"));
        copy(v->fail, sizeof v->fail, jl_str(c, "fail"));
        v->days = (int)jl_num(c, "days", 0);
        v->retry = (int)jl_num(c, "retry_after_s", 0);
    }
}
void fki_sub_free(fake_core *fk) {
    free(fk->sub);
    fk->sub = NULL;
}

static cc_req s_redeem(void *core, const char *code) {
    fake_core *fk = core;
    struct fk_sub *s = fk->sub;
    if (!code || s->nops >= (int)(sizeof s->ops / sizeof s->ops[0])) return 0;
    s->calls++;
    cc_req req = ++fk->next_req;
    s->ops[s->nops].req = req;
    s->ops[s->nops].at = fk->now + fk->op_delay;
    copy(s->ops[s->nops].code, sizeof s->ops[0].code, code);
    s->nops++;
    return req;
}
static void s_get(void *core, cc_subscriptions *out) {
    struct fk_sub *s = ((fake_core *)core)->sub;
    memset(out, 0, sizeof *out);
    out->known = true;
    for (int i = 0; i < s->np && out->count < CC_SUBSCRIPTIONS_MAX; i++) {
        cc_subscription *d = &out->items[out->count++];
        copy(d->code, sizeof d->code, s->plans[i].code);
        copy(d->name, sizeof d->name, s->plans[i].name);
        d->permanent = s->plans[i].permanent;
        d->starts_at_ms = s->plans[i].starts;
        d->expires_at_ms = s->plans[i].permanent ? 0 : s->plans[i].expires;
    }
    out->total = out->count;
}

static const struct { const char *name; int code; } REASONS[] = {
    { "not_found", CC_REDEEM_NOT_FOUND }, { "not_started", CC_REDEEM_NOT_STARTED }, { "already_redeemed", CC_REDEEM_ALREADY_REDEEMED },
    { "already_permanent", CC_REDEEM_ALREADY_PERMANENT }, { "plan_unavailable", CC_REDEEM_PLAN_UNAVAILABLE }, { "expired", CC_REDEEM_EXPIRED },
    { "exhausted", CC_REDEEM_EXHAUSTED }, { "voided", CC_REDEEM_VOIDED }, { "rate_limited", CC_REDEEM_RATE_LIMITED },
    { "invalid_format", CC_REDEEM_INVALID_FORMAT }, { "unavailable", CC_REDEEM_UNAVAILABLE }, { "network", CC_REDEEM_NETWORK },
    { "timeout", CC_REDEEM_TIMEOUT }, { "server", CC_REDEEM_SERVER },
};
static void push_fail(fake_core *fk, cc_req req, int reason, int retry, int64_t starts) {
    const char *name = "unknown";
    for (size_t i = 0; i < sizeof REASONS / sizeof REASONS[0]; i++)
        if (REASONS[i].code == reason) name = REASONS[i].name;
    char buf[256];
    int n = snprintf(buf, sizeof buf, "{\"ok\":false,\"reason\":\"%s\",\"fail\":0,\"status\":0,\"code\":null", name);
    if (retry > 0) n += snprintf(buf + n, sizeof buf - (size_t)n, ",\"retry_after_s\":%d", retry);
    if (starts > 0) n += snprintf(buf + n, sizeof buf - (size_t)n, ",\"starts_at_ms\":%lld", (long long)starts);
    snprintf(buf + n, sizeof buf - (size_t)n, "}");
    fk->sub->last_reason = reason;
    fki_push_event_ex(fk, req, CC_EV_REDEEM_RESULT, reason, "", buf);
}
static void complete(fake_core *fk, int k) {
    struct fk_sub *s = fk->sub;
    cc_req req = s->ops[k].req;
    char raw[80];
    copy(raw, sizeof raw, s->ops[k].code);
    memmove(&s->ops[k], &s->ops[k + 1], sizeof s->ops[0] * (size_t)(s->nops - k - 1));
    s->nops--;
    char norm[CC_REDEEM_CODE_MAX + 8];
    if (cc_redeem_normalize(raw, norm, sizeof norm) < 0) { push_fail(fk, req, CC_REDEEM_INVALID_FORMAT, 0, 0); return; }
    sb_code *c = NULL;
    for (int i = 0; i < s->nc; i++)
        if (!strcmp(s->codes[i].code, norm)) c = &s->codes[i];
    if (!c) { push_fail(fk, req, CC_REDEEM_NOT_FOUND, 0, 0); return; }
    if (c->fail[0]) {
        for (size_t i = 0; i < sizeof REASONS / sizeof REASONS[0]; i++)
            if (!strcmp(REASONS[i].name, c->fail)) {
                push_fail(fk, req, REASONS[i].code, c->retry, REASONS[i].code == CC_REDEEM_NOT_STARTED ? s->now_ms + 3 * 86400000LL : 0);
                return;
            }
    }
    if (c->used) { push_fail(fk, req, CC_REDEEM_ALREADY_REDEEMED, 0, 0); return; }
    sb_plan *p = NULL;
    for (int i = 0; i < s->np; i++)
        if (!strcmp(s->plans[i].code, c->plan_code)) p = &s->plans[i];
    if (p && p->permanent) { push_fail(fk, req, CC_REDEEM_ALREADY_PERMANENT, 0, 0); return; }
    bool extended = p != NULL;
    if (!p) {
        if (s->np >= SB_PLANS) { push_fail(fk, req, CC_REDEEM_PLAN_UNAVAILABLE, 0, 0); return; }
        p = &s->plans[s->np++];
        memset(p, 0, sizeof *p);
        copy(p->code, sizeof p->code, c->plan_code);
        copy(p->name, sizeof p->name, c->plan_name);
        p->starts = s->now_ms;
        p->expires = s->now_ms;
    }
    if (c->days <= 0) p->permanent = true;
    else p->expires = (p->expires > s->now_ms ? p->expires : s->now_ms) + (int64_t)c->days * 86400000LL;
    c->used = true;
    char buf[400];
    int n = snprintf(buf, sizeof buf, "{\"ok\":true,\"reason\":\"ok\",\"reward_type\":\"subscription_plan\",\"plan\":{\"code\":\"%s\",\"name\":\"%s\"},",
                     p->code, p->name);
    if (p->permanent) n += snprintf(buf + n, sizeof buf - (size_t)n, "\"duration_days\":null,\"expires_at\":null,\"expires_at_ms\":null,\"permanent\":true");
    else n += snprintf(buf + n, sizeof buf - (size_t)n, "\"duration_days\":%d,\"expires_at_ms\":%lld,\"permanent\":false", c->days, (long long)p->expires);
    snprintf(buf + n, sizeof buf - (size_t)n, ",\"extended\":%s}", extended ? "true" : "false");
    s->last_reason = CC_REDEEM_OK;
    char ch[64];
    snprintf(ch, sizeof ch, "{\"known\":true,\"count\":%d,\"generation\":%d}", s->np, s->calls);
    fki_push_event_ex(fk, req, CC_EV_REDEEM_RESULT, CC_REDEEM_OK, "", buf);
    fki_push_event_ex(fk, 0, CC_EV_SUBSCRIPTIONS_CHANGED, s->np, NULL, ch);
}
double fki_tick_sub(fake_core *fk, double now) {
    struct fk_sub *s = fk->sub;
    if (!s) return -1;
    for (int k = 0; k < s->nops;) {
        if (now >= s->ops[k].at) complete(fk, k);
        else k++;
    }
    double next = -1;
    for (int k = 0; k < s->nops; k++)
        if (next < 0 || s->ops[k].at - now < next) next = s->ops[k].at - now;
    return next;
}

static const bridge_sub_ops FAKE_OPS = { s_redeem, s_get };
const bridge_sub_ops *fki_sub_ops(const fake_core *fk) { return fk && fk->sub ? &FAKE_OPS : NULL; }
int fake_core_sub_calls(const fake_core *fk) { return fk && fk->sub ? fk->sub->calls : 0; }
int fake_core_sub_last_reason(const fake_core *fk) { return fk && fk->sub ? fk->sub->last_reason : -1; }
