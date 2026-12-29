/* 假核心：贴纸包（022 T034）。同核心 cc_sticker_packs_* / cc_sticker_pack_add / remove / cc_send_sticker 的数据形状：
 * 目录是固定的几个包（贴纸图取自 tests/fixtures/ui/images 里的文件名，假图片来源按文件名解码）；“我的贴纸包”是
 * owned_packs（fake_core_own_pack 或添加），按目录顺序给出。load 之前 get 的来源是 "none"（空），之后是 "server"。
 * 结果在下一次取事件时给出。失败注入：fake_core_fail_packs（加载 / 命令 / 目录）、fake_core_fail_pack_send（原图取不到）。 */
#include "fake_core.h"
#include "fake_core_internal.h"
#include "jsonl.h"

typedef struct { const char *id, *name, *key; } fk_stk;
typedef struct { const char *id, *name, *desc, *icon; int n; fk_stk it[6]; } fk_pack;

static const fk_pack CAT[] = {
    { "pk-fiesta", "Fiesta", "Globos, confeti y brindis", "sticker-party.png", 3,
      { { "st-party", "Fiesta", "sticker-party.png" }, { "st-face", "Carita", "face.png" }, { "st-bands", "Bandas", "bands.png" } } },
    { "pk-animales", "Animales", "Mascotas y animales graciosos", "face.png", 4,
      { { "an-1", "Gato", "face.png" }, { "an-2", "Perro", "alpha.png" }, { "an-3", "Panda", "bands.png" }, { "an-4", "Zorro", "sticker-party.png" } } },
    { "pk-cafe", "Café y comida", "Para antes de la comida", "bands.png", 2,
      { { "cf-1", "Café", "bands.png" }, { "cf-2", "Pizza", "alpha.png" } } },
    { "pk-viaje", "Viajes", "Maletas, mapas y paisajes", "viewer-parcel.png", 5,
      { { "vj-1", "Maleta", "viewer-parcel.png" }, { "vj-2", "Mapa", "viewer-receipt.png" }, { "vj-3", "Avión", "face.png" },
        { "vj-4", "Playa", "bands.png" }, { "vj-5", "Tren", "alpha.png" } } },
    { "pk-oficina", "Oficina", "Reuniones y entregas", "viewer-receipt.png", 2,
      { { "of-1", "Reunión", "viewer-receipt.png" }, { "of-2", "Entrega", "viewer-parcel.png" } } },
};
#define NCAT ((int)(sizeof CAT / sizeof CAT[0]))

static const fk_pack *find_pack(const char *id) {
    for (int i = 0; id && i < NCAT; i++)
        if (strcmp(CAT[i].id, id) == 0) return &CAT[i];
    return NULL;
}
static int owned_at(const fake_core *fk, const char *id) {
    for (int i = 0; i < fk->nowned; i++)
        if (strcmp(fk->owned_packs[i], id) == 0) return i;
    return -1;
}

cc_req fki_s_sp_load(void *core) {
    fake_core *fk = core;
    fk->pk_load_calls++;
    cc_req req = ++fk->next_req;
    if (fk->pk_fail_load > 0) {
        fk->pk_fail_load--;
        fki_push_event(fk, req, CC_EV_FAILED, "{\"fail\":1,\"kind\":\"offline\",\"status\":0,\"code\":null,\"server_message\":null}");
        return req;
    }
    fk->pk_loaded = true;
    fki_push_event(fk, req, CC_EV_DONE, "{\"count\":0,\"items\":0,\"truncated\":false}");
    fki_push_event(fk, 0, CC_EV_STICKER_PACKS, "{\"source\":\"server\"}");
    return req;
}

int fki_s_sp_get(void *core, char *buf, size_t cap) {
    fake_core *fk = core;
    sb b = { 0 };
    bool any = false;
    fki_sb_put(&b, "{\"source\":");
    fki_sb_qstr(&b, fk->pk_loaded ? "server" : "none");
    fki_sb_put(&b, ",\"loaded_at_ms\":0,\"truncated\":false,\"packs\":[");
    int shown = 0;
    for (int i = 0; i < NCAT; i++) {   /* 按添加顺序（owned_packs 的顺序）给出 */
        (void)i;
    }
    for (int k = 0; k < fk->nowned; k++) {
        const fk_pack *p = find_pack(fk->owned_packs[k]);
        if (!p) continue;
        if (shown++) fki_sb_put(&b, ",");
        any = false;
        fki_sb_put(&b, "{");
        fki_kv_str(&b, &any, "id", p->id);
        fki_kv_str(&b, &any, "name", p->name);
        fki_kv_str(&b, &any, "description", p->desc);
        fki_kv_str(&b, &any, "icon_object_key", p->icon);
        fki_kv_str(&b, &any, "pack_type", "sticker");
        fki_sb_put(&b, ",\"items\":[");
        for (int j = 0; j < p->n; j++) {
            bool a2 = false;
            if (j) fki_sb_put(&b, ",");
            fki_sb_put(&b, "{");
            fki_kv_str(&b, &a2, "id", p->it[j].id);
            fki_kv_str(&b, &a2, "name", p->it[j].name);
            fki_kv_str(&b, &a2, "image_object_key", p->it[j].key);
            fki_kv_int(&b, &a2, "sort_order", j);
            fki_sb_put(&b, "}");
        }
        fki_sb_put(&b, "]}");
    }
    fki_sb_put(&b, "]}");
    int n = -1;
    if (!b.oom && b.p) {
        size_t len = strlen(b.p);
        if (len + 1 <= cap) {
            memcpy(buf, b.p, len + 1);
            n = (int)len;
        } else {
            if (cap) buf[0] = 0;
            n = CC_ERR_TOO_BIG;
        }
    }
    free(b.p);
    return n;
}

static bool lower_has(const char *hay, const char *needle) {
    size_t n = strlen(needle);
    for (; *hay; hay++) {
        size_t i = 0;
        while (i < n && hay[i] && (hay[i] | 0x20) == (needle[i] | 0x20)) i++;
        if (i == n) return true;
    }
    return !n;
}

static cc_req catalog(fake_core *fk, const char *kw) {
    cc_req req = ++fk->next_req;
    if (fk->pk_fail_avail > 0) {
        fk->pk_fail_avail--;
        fki_push_event(fk, req, CC_EV_FAILED, "{\"fail\":1,\"kind\":\"offline\",\"status\":0,\"code\":null,\"server_message\":null}");
        return req;
    }
    sb b = { 0 };
    fki_sb_put(&b, "{\"packs\":[");
    int shown = 0;
    for (int i = 0; i < NCAT; i++) {
        const fk_pack *p = &CAT[i];
        if (kw && kw[0] && !lower_has(p->name, kw) && !lower_has(p->desc, kw)) continue;
        bool any = false;
        if (shown++) fki_sb_put(&b, ",");
        fki_sb_put(&b, "{");
        fki_kv_str(&b, &any, "id", p->id);
        fki_kv_str(&b, &any, "name", p->name);
        fki_kv_str(&b, &any, "description", p->desc);
        fki_kv_str(&b, &any, "icon_object_key", p->icon);
        fki_kv_str(&b, &any, "pack_type", "sticker");
        fki_sb_put(&b, owned_at(fk, p->id) >= 0 ? ",\"added\":true" : ",\"added\":false");
        fki_sb_put(&b, "}");
    }
    fki_sb_put(&b, "],\"truncated\":false}");
    fki_push_event(fk, req, CC_EV_DONE, b.oom ? "{\"packs\":[]}" : b.p);
    free(b.p);
    return req;
}
cc_req fki_s_sp_available(void *core) {
    fake_core *fk = core;
    fk->pk_avail_calls++;
    return catalog(fk, NULL);
}
cc_req fki_s_sp_search(void *core, const char *keyword) {
    fake_core *fk = core;
    fk->pk_search_calls++;
    snprintf(fk->pk_last_search, sizeof fk->pk_last_search, "%s", keyword ? keyword : "");
    return catalog(fk, keyword);
}

static cc_req cmd(fake_core *fk, const char *id, bool add) {
    cc_req req = ++fk->next_req;
    const fk_pack *p = find_pack(id);
    int at = id ? owned_at(fk, id) : -1;
    if (!p || (add ? 0 : at < 0) || fk->pk_fail_cmd > 0) {   /* 包不存在 404 / 没添加过 404 / 注入失败 */
        if (fk->pk_fail_cmd > 0) fk->pk_fail_cmd--;
        fki_push_event(fk, req, CC_EV_FAILED, "{\"fail\":6,\"kind\":\"not_found\",\"status\":404,\"code\":null,\"server_message\":null}");
        return req;
    }
    if (add && at < 0 && fk->nowned < (int)(sizeof fk->owned_packs / sizeof fk->owned_packs[0]))
        snprintf(fk->owned_packs[fk->nowned++], sizeof fk->owned_packs[0], "%s", id);
    if (!add) {
        memmove(fk->owned_packs[at], fk->owned_packs[at + 1], sizeof fk->owned_packs[0] * (size_t)(fk->nowned - at - 1));
        fk->nowned--;
    }
    char pl[200];
    snprintf(pl, sizeof pl, "{\"pack_id\":\"%s\",\"op\":\"%s\",\"reloaded\":true}", id, add ? "add" : "remove");
    fki_push_event(fk, req, CC_EV_DONE, pl);
    fk->pk_loaded = true;
    fki_push_event(fk, 0, CC_EV_STICKER_PACKS, "{\"source\":\"server\"}");
    return req;
}
cc_req fki_s_sp_add(void *core, const char *pack_id) {
    fake_core *fk = core;
    fk->pk_add_calls++;
    return cmd(fk, pack_id, true);
}
cc_req fki_s_sp_remove(void *core, const char *pack_id) {
    fake_core *fk = core;
    fk->pk_remove_calls++;
    return cmd(fk, pack_id, false);
}

/* cc_send_sticker：贴纸须在我的贴纸包里且有原图键，否则不受理（返回 0） */
cc_req fki_s_send_pack_sticker(void *core, const char *room, const char *pack, const char *item, const char *quoted, char *lid, size_t cap) {
    fake_core *fk = core;
    fk->pk_send_calls++;
    snprintf(fk->pk_last_send, sizeof fk->pk_last_send, "%s/%s", pack ? pack : "", item ? item : "");
    const fk_pack *p = find_pack(pack);
    if (!p || owned_at(fk, pack) < 0 || !item) return 0;
    const fk_stk *st = NULL;
    for (int i = 0; i < p->n; i++)
        if (strcmp(p->it[i].id, item) == 0) st = &p->it[i];
    if (!st || !st->key[0]) return 0;
    sb b = { 0 };
    bool any = false;
    fki_sb_put(&b, "[{");
    fki_kv_str(&b, &any, "type", "image");
    fki_kv_str(&b, &any, "key", st->key);
    fki_sb_put(&b, ",\"extra\":{\"sticker\":{");
    any = false;
    fki_kv_str(&b, &any, "pack_id", pack);
    fki_kv_str(&b, &any, "item_id", item);
    fki_sb_put(&b, "}}}]");
    cc_req r = b.oom ? 0 : fki_send_sticker_impl(fk, room, b.p, quoted, lid, cap, true);
    free(b.p);
    return r;
}

/* ---- 测试与截图用 ---- */
void fake_core_fail_packs(fake_core *fk, int load, int cmd, int avail) {
    fk->pk_fail_load = load;
    fk->pk_fail_cmd = cmd;
    fk->pk_fail_avail = avail;
}
void fake_core_fail_pack_send(fake_core *fk, int n, const char *reason) {
    fk->pk_send_fail = n;
    snprintf(fk->pk_send_reason, sizeof fk->pk_send_reason, "%s", reason ? reason : "sticker_fetch");
}
int fake_core_pack_calls(const fake_core *fk, int which) {
    switch (which) {
    case 0: return fk->pk_load_calls;
    case 1: return fk->pk_avail_calls;
    case 2: return fk->pk_search_calls;
    case 3: return fk->pk_add_calls;
    case 4: return fk->pk_remove_calls;
    default: return fk->pk_send_calls;
    }
}
const char *fake_core_pack_last_search(const fake_core *fk) { return fk->pk_last_search; }
const char *fake_core_pack_last_send(const fake_core *fk) { return fk->pk_last_send; }
bool fake_core_pack_owned(const fake_core *fk, const char *id) { return id && owned_at(fk, id) >= 0; }
