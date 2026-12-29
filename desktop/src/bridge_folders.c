/* bridge：自定义会话分组的管理命令（新建 / 修改 / 删除 / 排序）。
 * 合同同服务端 /chat-folders：创建与修改带 name、emoji（null 清除）、include_types、exclude_flags、include_room_ids、
 * exclude_room_ids；排序是单独的 PUT /chat-folders/order（核心 cc_chat_folders_reorder，传全部分组 id 的新顺序）。
 * 不做乐观更新：核心确认并刷新缓存后，分组在下一份会话快照（folders_json）里变化。 */
#include "bridge_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct { char *p; size_t n, cap; bool oom; } jbuf;

static void jput(jbuf *j, const char *s, size_t n) {
    if (j->oom) return;
    if (j->n + n + 1 > j->cap) {
        size_t cap = j->cap ? j->cap : 512;
        while (cap < j->n + n + 1) cap *= 2;
        char *np = realloc(j->p, cap);
        if (!np) { j->oom = true; return; }
        j->p = np;
        j->cap = cap;
    }
    memcpy(j->p + j->n, s, n);
    j->n += n;
    j->p[j->n] = 0;
}
static void jputs(jbuf *j, const char *s) { jput(j, s, strlen(s)); }
static void jstr(jbuf *j, const char *s) {
    jputs(j, "\"");
    for (const unsigned char *c = (const unsigned char *)s; *c; c++) {
        char t[8];
        if (*c == '"' || *c == '\\') { t[0] = '\\'; t[1] = (char)*c; jput(j, t, 2); }
        else if (*c < 0x20) { snprintf(t, sizeof t, "\\u%04x", *c); jputs(j, t); }
        else jput(j, (const char *)c, 1);
    }
    jputs(j, "\"");
}
static void jids(jbuf *j, const char *key, const char *const *ids, int n) {
    jputs(j, ",\"");
    jputs(j, key);
    jputs(j, "\":[");
    for (int i = 0; i < n; i++) {
        if (i) jputs(j, ",");
        jstr(j, ids[i]);
    }
    jputs(j, "]");
}

static int utf8_chars(const char *s) {
    int n = 0;
    for (; s && *s; s++) if (((unsigned char)*s & 0xC0) != 0x80) n++;
    return n;
}
static bool trimmed_empty(const char *s) {
    for (; s && *s; s++) if (*s != ' ' && *s != '\t' && *s != '\n' && *s != '\r') return false;
    return true;
}
static bool draft_ok(const bridge_folder_draft *d) {
    if (!d || !d->name || trimmed_empty(d->name)) return false;
    if (utf8_chars(d->name) > BRIDGE_FOLDER_NAME_MAX || utf8_chars(d->emoji) > BRIDGE_FOLDER_EMOJI_MAX) return false;
    return d->n_include <= BRIDGE_FOLDER_ROOMS_MAX && d->n_exclude <= BRIDGE_FOLDER_ROOMS_MAX &&
           d->include_types >= 0 && d->include_types <= 31 && d->exclude_flags >= 0 && d->exclude_flags <= 7;
}
static char *draft_json(const bridge_folder_draft *d) {
    jbuf j = { 0 };
    char t[32];
    jputs(&j, "{\"name\":");
    jstr(&j, d->name);
    jputs(&j, ",\"emoji\":");
    if (d->emoji && !trimmed_empty(d->emoji)) jstr(&j, d->emoji);
    else jputs(&j, "null");
    snprintf(t, sizeof t, ",\"include_types\":%d", d->include_types);
    jputs(&j, t);
    snprintf(t, sizeof t, ",\"exclude_flags\":%d", d->exclude_flags);
    jputs(&j, t);
    jids(&j, "include_room_ids", d->include_ids, d->n_include);
    jids(&j, "exclude_room_ids", d->exclude_ids, d->n_exclude);
    jputs(&j, "}");
    if (j.oom) { free(j.p); return NULL; }
    return j.p;
}

bool bridge_folders_supported(const bridge *b) {
    return b && !b->blocked && !b->fold.unsupported && b->src.folder_create && b->src.folder_update && b->src.folder_delete;
}
int bridge_folders_max(const bridge *b) { return b && b->fold.max > 0 ? b->fold.max : 20; }
bool bridge_folder_busy(const bridge *b) {
    for (int i = 0; b && i < b->nops; i++)
        if (b->ops[i].kind == OP_FOLDER) return true;
    return false;
}
static bool submit(bridge *b, cc_req r) {
    if (!r) return false;
    br_track(b, r, OP_FOLDER);
    return true;
}
bool bridge_folder_create(bridge *b, const bridge_folder_draft *d) {
    if (!bridge_folders_supported(b) || bridge_folder_busy(b) || !draft_ok(d)) return false;
    if (b->list_vm.nfolders >= bridge_folders_max(b)) return false;
    char *json = draft_json(d);
    if (!json) return false;
    bool ok = submit(b, b->src.folder_create(b->src.core, json));
    free(json);
    return ok;
}
bool bridge_folder_update(bridge *b, const char *folder_id, const bridge_folder_draft *d) {
    if (!bridge_folders_supported(b) || bridge_folder_busy(b) || !br_nz(folder_id) || !draft_ok(d)) return false;
    char *json = draft_json(d);
    if (!json) return false;
    bool ok = submit(b, b->src.folder_update(b->src.core, folder_id, json));
    free(json);
    return ok;
}
bool bridge_folder_delete(bridge *b, const char *folder_id) {
    if (!bridge_folders_supported(b) || bridge_folder_busy(b) || !br_nz(folder_id)) return false;
    return submit(b, b->src.folder_delete(b->src.core, folder_id));
}
bool bridge_folders_reorder(bridge *b, const char *const *folder_ids, int n) {
    if (!bridge_folders_supported(b) || !b->src.folders_reorder || bridge_folder_busy(b) || !folder_ids || n < 2) return false;
    return submit(b, b->src.folders_reorder(b->src.core, folder_ids, (size_t)n));
}
void br_folder_on_result(bridge *b, const cc_event *ev) {
    bool failed = ev->kind == CC_EV_FAILED && br_payload_fail(ev->payload_json) != CC_FAIL_CANCELLED;
    b->fold.result = failed ? -1 : 1;
}
int bridge_folder_take_result(bridge *b) {
    int r = b ? b->fold.result : 0;
    if (b) b->fold.result = 0;
    return r;
}
