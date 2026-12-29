/* bridge：本机缓存占用（022 T050）。规则见 bridge.h “本机缓存占用”一节。 */
#include "bridge_internal.h"

struct br_storage {
    bridge_storage st;
    bool have;
    int state;                 /* BRIDGE_PK_* */
    cc_req stats_req, clear_req;
    bool has_result, res_ok;   /* 清理结果（一次性） */
    uint64_t res_freed;
};

static struct br_storage *bs(bridge *b) {
    if (!b->storage) b->storage = calloc(1, sizeof *b->storage);
    return b->storage;
}

void br_storage_reset(bridge *b) {
    if (b && b->storage) memset(b->storage, 0, sizeof *b->storage);
}

void br_storage_free(bridge *b) {
    if (!b) return;
    free(b->storage);
    b->storage = NULL;
}

bool bridge_storage_supported(const bridge *b) { return b && b->src.cache_stats && b->src.cache_clear; }

void bridge_storage_refresh(bridge *b, bool force) {
    struct br_storage *s = bridge_storage_supported(b) ? bs(b) : NULL;
    if (!s || s->stats_req || s->clear_req) return;
    if (!force && (s->state == BRIDGE_PK_READY || s->state == BRIDGE_PK_FAILED)) return;
    cc_req r = b->src.cache_stats(b->src.core);
    s->stats_req = r;
    s->state = r ? BRIDGE_PK_LOADING : BRIDGE_PK_FAILED;
}

int bridge_storage_state(const bridge *b) { return b && b->storage ? b->storage->state : BRIDGE_PK_IDLE; }

const bridge_storage *bridge_storage_get(const bridge *b) { return b && b->storage && b->storage->have ? &b->storage->st : NULL; }

bool bridge_storage_clear(bridge *b, unsigned mask) {
    struct br_storage *s = bridge_storage_supported(b) && mask ? bs(b) : NULL;
    if (!s || s->clear_req) return false;
    cc_req r = b->src.cache_clear(b->src.core, mask);
    if (!r) {
        s->has_result = true;
        s->res_ok = false;
        s->res_freed = 0;
        return false;
    }
    s->clear_req = r;
    s->has_result = false;
    return true;
}

bool bridge_storage_clearing(const bridge *b) { return b && b->storage && b->storage->clear_req != 0; }

bool bridge_storage_take_result(bridge *b, bool *ok, uint64_t *freed) {
    struct br_storage *s = b ? b->storage : NULL;
    if (!s || !s->has_result) return false;
    s->has_result = false;
    if (ok) *ok = s->res_ok;
    if (freed) *freed = s->res_freed;
    return true;
}

static bool parse_stats(struct br_storage *s, const char *payload, uint64_t *freed) {
    jl_doc *d = payload && payload[0] ? jl_parse(payload, strlen(payload), NULL, 0) : NULL;
    const jl_val *o = jl_root(d);
    if (!d || !o) {
        jl_free(d);
        return false;
    }
    s->st.images = (uint64_t)jl_num(o, "images", 0);
    s->st.downloads = (uint64_t)jl_num(o, "downloads", 0);
    s->st.media = (uint64_t)jl_num(o, "media", 0);
    s->st.stickers = (uint64_t)jl_num(o, "stickers", 0);
    s->st.other = (uint64_t)jl_num(o, "other", 0);
    s->st.asr = (uint64_t)jl_num(o, "asr", 0);
    s->st.total = s->st.images + s->st.downloads + s->st.media + s->st.stickers + s->st.other + s->st.asr;
    if (freed) *freed = (uint64_t)jl_num(o, "freed", 0);
    s->have = true;
    jl_free(d);
    return true;
}

bool br_storage_on_event(bridge *b, const cc_event *ev) {
    struct br_storage *s = b ? b->storage : NULL;
    if (!s || !ev->req || (ev->kind != CC_EV_DONE && ev->kind != CC_EV_FAILED)) return false;
    if (ev->req == s->stats_req) {
        s->stats_req = 0;
        s->state = ev->kind == CC_EV_DONE && parse_stats(s, ev->payload_json, NULL) ? BRIDGE_PK_READY : BRIDGE_PK_FAILED;
        return true;
    }
    if (ev->req == s->clear_req) {
        s->clear_req = 0;
        uint64_t freed = 0;
        bool ok = ev->kind == CC_EV_DONE && parse_stats(s, ev->payload_json, &freed);
        if (ok) s->state = BRIDGE_PK_READY;
        bridge_attachment_cache_reset(b);   /* 自动下载的文件可能被清掉了 */
        s->has_result = true;
        s->res_ok = ok;
        s->res_freed = ok ? freed : 0;
        return true;
    }
    return false;
}
