/* 假核心：自定义会话分组的增删改与排序（022 T-folders）。
 * 夹具根上 "folders_json"（服务端 GET /chat-folders 的形状）解析成内存数组；增删改与排序之后重新生成整段 JSON，
 * 换掉 fk->folders_json 并让会话列表快照代号前进，bridge 重取后就能看到新分组。
 * 命令按服务端合同：名称 1..24 字符、emoji ≤ 16、最多 max_folders 个；失败注入 fake_core_fail_folder。 */
#include "fake_core_internal.h"
#include "fake_core.h"
#include "jsonl.h"
#include "test_alloc.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    char id[48], name[128], emoji[72];
    int types, excl;
    char **inc, **exc;
    int ninc, nexc;
} fk_folder;

struct fk_folders {
    fk_folder *f;
    int n, seq, max;
    char *json;
    int fail;
    int calls;
};

static void ids_free(char **a, int n) {
    for (int i = 0; i < n; i++) free(a[i]);
    free(a);
}
static void folder_clear(fk_folder *f) {
    ids_free(f->inc, f->ninc);
    ids_free(f->exc, f->nexc);
    memset(f, 0, sizeof *f);
}
static void ids_from(const jl_val *arr, char ***out, int *n) {
    ids_free(*out, *n);
    *out = NULL;
    *n = 0;
    size_t cnt = jl_count(arr);
    if (!cnt) return;
    *out = calloc(cnt, sizeof(char *));
    if (!*out) return;
    for (size_t i = 0; i < cnt; i++) {
        const jl_val *s = jl_at(arr, i);
        if (!s || s->type != JL_STR || !s->str[0]) continue;
        char *c = chatly_strdup(s->str);
        if (c) (*out)[(*n)++] = c;   /* 内存不足跳过这一项，不存 NULL */
    }
}
static void put_ids(sb *b, const char *key, char **a, int n) {
    fki_sb_put(b, ",\"");
    fki_sb_put(b, key);
    fki_sb_put(b, "\":[");
    for (int i = 0; i < n; i++) {
        if (i) fki_sb_put(b, ",");
        fki_sb_qstr(b, a[i]);
    }
    fki_sb_put(b, "]");
}
static void rebuild(fake_core *fk) {
    struct fk_folders *s = fk->fo;
    sb b = { 0 };
    bool any = false;
    fki_sb_put(&b, "{");
    fki_kv_bool(&b, &any, "supported", true);
    fki_kv_int(&b, &any, "max_folders", s->max);
    fki_sb_key(&b, &any, "folders");
    fki_sb_put(&b, "[");
    for (int i = 0; i < s->n; i++) {
        const fk_folder *f = &s->f[i];
        bool a2 = false;
        if (i) fki_sb_put(&b, ",");
        fki_sb_put(&b, "{");
        fki_kv_str(&b, &a2, "id", f->id);
        fki_kv_str(&b, &a2, "name", f->name);
        if (f->emoji[0]) fki_kv_str(&b, &a2, "emoji", f->emoji);
        fki_kv_int(&b, &a2, "include_types", f->types);
        fki_kv_int(&b, &a2, "exclude_flags", f->excl);
        fki_kv_int(&b, &a2, "position", i);
        put_ids(&b, "include_room_ids", f->inc, f->ninc);
        put_ids(&b, "exclude_room_ids", f->exc, f->nexc);
        fki_sb_put(&b, "}");
    }
    fki_sb_put(&b, "]}");
    if (b.oom) { free(b.p); return; }
    free(s->json);
    s->json = b.p;
    fk->folders_json = s->json;
    fki_touch_list(fk);
}

void fki_folders_parse(fake_core *fk) {
    struct fk_folders *s = calloc(1, sizeof *s);
    if (!s) return;
    fk->fo = s;
    s->max = 20;
    if (!fk->folders_json) return;
    jl_doc *d = jl_parse(fk->folders_json, strlen(fk->folders_json), NULL, 0);
    const jl_val *root = jl_root(d);
    s->max = (int)jl_num(root, "max_folders", 20);
    const jl_val *arr = jl_get(root, "folders");
    size_t n = jl_count(arr);
    s->f = calloc(n ? n : 1, sizeof(fk_folder));
    for (size_t i = 0; s->f && i < n; i++) {
        const jl_val *o = jl_at(arr, i);
        const jl_val *del = jl_get(o, "deleted_at");
        if (!jl_str(o, "id") || !jl_str(o, "name") || (del && del->type != JL_NULL)) continue;
        fk_folder *f = &s->f[s->n++];
        snprintf(f->id, sizeof f->id, "%s", jl_str(o, "id"));
        snprintf(f->name, sizeof f->name, "%s", jl_str(o, "name"));
        if (jl_str(o, "emoji")) snprintf(f->emoji, sizeof f->emoji, "%s", jl_str(o, "emoji"));
        f->types = (int)jl_num(o, "include_types", 0);
        f->excl = (int)jl_num(o, "exclude_flags", 0);
        ids_from(jl_get(o, "include_room_ids"), &f->inc, &f->ninc);
        ids_from(jl_get(o, "exclude_room_ids"), &f->exc, &f->nexc);
    }
    jl_free(d);
}
void fki_folders_free(fake_core *fk) {
    struct fk_folders *s = fk->fo;
    if (!s) return;
    for (int i = 0; i < s->n; i++) folder_clear(&s->f[i]);
    free(s->f);
    free(s->json);
    free(s);
    fk->fo = NULL;
}

static int utf8_chars(const char *s) {
    int n = 0;
    for (; *s; s++) if (((unsigned char)*s & 0xC0) != 0x80) n++;
    return n;
}
/* 注入的失败：在改动任何状态之前判定 */
static bool inject(struct fk_folders *s) {
    if (s->fail <= 0) return false;
    s->fail--;
    return true;
}
static cc_req finish(fake_core *fk, bool ok) {
    struct fk_folders *s = fk->fo;
    cc_req req = ++fk->next_req;
    s->calls++;
    if (!ok) {
        fki_push_event(fk, req, CC_EV_FAILED, "{\"fail\":1,\"kind\":\"offline\",\"status\":0,\"code\":null}");
        return req;
    }
    rebuild(fk);
    fki_push_event(fk, req, CC_EV_DONE, "{}");
    return req;
}
/* 把 JSON 里出现的字段写进 f；name 不合规返回 false */
static bool apply(fk_folder *f, const jl_val *o) {
    const jl_val *v = jl_get(o, "name");
    if (v) {
        int n = v->type == JL_STR ? utf8_chars(v->str) : 0;
        if (n < 1 || n > 24) return false;
        snprintf(f->name, sizeof f->name, "%s", v->str);
    }
    v = jl_get(o, "emoji");
    if (v) {
        if (v->type == JL_STR && utf8_chars(v->str) > 16) return false;
        snprintf(f->emoji, sizeof f->emoji, "%s", v->type == JL_STR ? v->str : "");
    }
    v = jl_get(o, "include_types");
    if (v) f->types = (int)v->num;
    v = jl_get(o, "exclude_flags");
    if (v) f->excl = (int)v->num;
    if (jl_get(o, "include_room_ids")) ids_from(jl_get(o, "include_room_ids"), &f->inc, &f->ninc);
    if (jl_get(o, "exclude_room_ids")) ids_from(jl_get(o, "exclude_room_ids"), &f->exc, &f->nexc);
    return f->ninc <= 200 && f->nexc <= 200;
}
static int find(const struct fk_folders *s, const char *id) {
    for (int i = 0; id && i < s->n; i++)
        if (strcmp(s->f[i].id, id) == 0) return i;
    return -1;
}

cc_req fki_s_folder_create(void *core, const char *json) {
    fake_core *fk = core;
    struct fk_folders *s = fk->fo;
    if (!s || !json) return 0;
    if (inject(s)) return finish(fk, false);
    jl_doc *d = jl_parse(json, strlen(json), NULL, 0);
    bool ok = d && jl_get(jl_root(d), "name") && s->n < s->max;
    fk_folder f;
    memset(&f, 0, sizeof f);
    if (ok) ok = apply(&f, jl_root(d));
    jl_free(d);
    if (ok) {
        fk_folder *nf = realloc(s->f, sizeof(fk_folder) * (size_t)(s->n + 1));
        if (!nf) ok = false;
        else {
            s->f = nf;
            snprintf(f.id, sizeof f.id, "f-new-%d", ++s->seq);
            s->f[s->n++] = f;
        }
    }
    if (!ok) folder_clear(&f);
    return finish(fk, ok);
}
cc_req fki_s_folder_update(void *core, const char *id, const char *json) {
    fake_core *fk = core;
    struct fk_folders *s = fk->fo;
    if (!s || !json) return 0;
    if (inject(s)) return finish(fk, false);
    int k = find(s, id);
    jl_doc *d = jl_parse(json, strlen(json), NULL, 0);
    bool ok = d && k >= 0 && apply(&s->f[k], jl_root(d));
    jl_free(d);
    return finish(fk, ok);
}
cc_req fki_s_folder_delete(void *core, const char *id) {
    fake_core *fk = core;
    struct fk_folders *s = fk->fo;
    if (!s) return 0;
    if (inject(s)) return finish(fk, false);
    int k = find(s, id);
    if (k >= 0) {
        folder_clear(&s->f[k]);
        memmove(&s->f[k], &s->f[k + 1], sizeof(fk_folder) * (size_t)(s->n - k - 1));
        s->n--;
    }
    return finish(fk, k >= 0);
}
cc_req fki_s_folders_reorder(void *core, const char *const *ids, size_t n) {
    fake_core *fk = core;
    struct fk_folders *s = fk->fo;
    if (!s || !n) return 0;
    if (inject(s)) return finish(fk, false);
    bool ok = n == (size_t)s->n;
    int *order = ok ? calloc(n, sizeof(int)) : NULL;
    char *seen = ok ? calloc(n, 1) : NULL;
    ok = ok && order && seen;
    for (size_t i = 0; ok && i < n; i++) {   /* 先整体校验：每个 id 存在且不重复 */
        int k = find(s, ids[i]);
        if (k < 0 || seen[k]) ok = false;
        else { seen[k] = 1; order[i] = k; }
    }
    if (ok) {
        fk_folder *nf = calloc(n, sizeof(fk_folder));
        if (nf) {
            for (size_t i = 0; i < n; i++) nf[i] = s->f[order[i]];
            free(s->f);
            s->f = nf;
        } else ok = false;
    }
    free(order);
    free(seen);
    return finish(fk, ok);
}
void fake_core_fail_folder(fake_core *fk, int n) {
    if (fk && fk->fo) fk->fo->fail = n;
}
int fake_core_folder_calls(const fake_core *fk) { return fk && fk->fo ? fk->fo->calls : 0; }
