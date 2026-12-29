/* bridge：订阅与兑换码（023），见 bridge_subscription.h。 */
#include "bridge_internal.h"
#include "bridge_subscription.h"

static cc_req c_redeem(void *c, const char *code) { return cc_redeem_code(c, code); }
static void c_get(void *c, cc_subscriptions *out) { cc_subscriptions_get(c, out); }
const bridge_sub_ops bridge_sub_core_ops = { c_redeem, c_get };

struct br_sub {
    cc_req req;
    cc_subscriptions snap;
    bool has_res;
    vm_redeem res;
};
static const bridge_sub_ops *ops_of(const bridge *b) { return b ? b->src.subscription : NULL; }
static struct br_sub *sub_of(bridge *b) {
    if (!b->sb) b->sb = calloc(1, sizeof *b->sb);
    return b->sb;
}
bool bridge_sub_supported(const bridge *b) { return ops_of(b) != NULL; }

const cc_subscriptions *bridge_sub_list(bridge *b) {
    static const cc_subscriptions EMPTY;
    const bridge_sub_ops *o = ops_of(b);
    struct br_sub *s = o && o->get ? sub_of(b) : NULL;
    if (!s) return &EMPTY;
    memset(&s->snap, 0, sizeof s->snap);
    o->get(b->src.core, &s->snap);
    return &s->snap;
}
bool bridge_sub_busy(const bridge *b) { return b && b->sb && b->sb->req != 0; }
bool bridge_sub_redeem(bridge *b, const char *code) {
    const bridge_sub_ops *o = ops_of(b);
    if (!o || !o->redeem || !code || b->blocked) return false;
    struct br_sub *s = sub_of(b);
    if (!s || s->req) return false;
    cc_req r = o->redeem(b->src.core, code);
    if (!r) return false;
    s->req = r;
    s->has_res = false;
    return true;
}
bool bridge_sub_take_result(bridge *b, vm_redeem *out) {
    if (!b || !b->sb || !b->sb->has_res) return false;
    if (out) *out = b->sb->res;
    b->sb->has_res = false;
    return true;
}

bool br_sub_on_event(bridge *b, const cc_event *ev) {
    struct br_sub *s = b->sb;
    if (!s || ev->kind != CC_EV_REDEEM_RESULT || !ev->req || ev->req != s->req) return false;
    s->req = 0;
    jl_doc *d = ev->payload_json && ev->payload_json[0] ? jl_parse(ev->payload_json, strlen(ev->payload_json), NULL, 0) : NULL;
    const jl_val *o = jl_root(d);
    memset(&s->res, 0, sizeof s->res);
    s->res.reason = ev->code;
    s->res.ok = ev->code == CC_REDEEM_OK;
    const char *pn = jl_str(jl_get(o, "plan"), "name");
    br_copy_utf8(s->res.plan, sizeof s->res.plan, pn ? pn : "");
    const char *pc = jl_str(jl_get(o, "plan"), "code");
    br_copy_utf8(s->res.plan_code, sizeof s->res.plan_code, pc ? pc : "");
    s->res.permanent = jl_bool(o, "permanent", false);
    s->res.extended = jl_bool(o, "extended", false);
    s->res.expires_ms = (int64_t)jl_num(o, s->res.ok ? "expires_at_ms" : "starts_at_ms", 0);
    s->res.retry_after_s = (int)jl_num(o, "retry_after_s", 0);
    s->has_res = true;
    jl_free(d);
    return true;
}
void br_sub_reset(bridge *b) {
    if (b && b->sb) memset(b->sb, 0, sizeof *b->sb);
}
void br_sub_free(bridge *b) {
    if (!b || !b->sb) return;
    free(b->sb);
    b->sb = NULL;
}
