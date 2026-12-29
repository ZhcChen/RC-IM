/* 输入状态：见 typing.h。 */
#include "typing.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>

#include "json.h"
#include "thread.h"

#define ID_MAX CC_TYPING_ID_MAX

typedef struct {
    char room[ID_MAX], user[ID_MAX];
    uint64_t expires;
} entry;

struct cc_typing {
    cc_typing_host h;
    cc_mutex mu;
    cc_cond cv;
    cc_thread thread;
    bool timer, stop, enabled;
    /* 上报 */
    char active[ID_MAX];
    uint64_t last_sent, idle_due;
    /* 显示：按开始输入的先后追加，续期不改顺序 */
    entry *e;
    size_t n, cap;
};

static void lower_copy(char *dst, size_t cap, const char *s) {
    size_t i = 0;
    for (; s && s[i] && i + 1 < cap; i++) dst[i] = (char)tolower((unsigned char)s[i]);
    dst[i] = 0;
}

static bool id_ok(const char *s) { return s && *s && strlen(s) < ID_MAX; }

static bool blank(const char *s) {
    for (; s && *s; s++)
        if (*s != ' ' && *s != '\t' && *s != '\r' && *s != '\n') return false;
    return true;
}

/* ---------------------------------------------------------------- 上报（持 mu） */

static void out_stop_locked(cc_typing *t) {
    if (!t->active[0]) return;
    char room[ID_MAX];
    memcpy(room, t->active, sizeof room);
    t->active[0] = 0;
    t->last_sent = t->idle_due = 0;
    if (t->h.send) t->h.send(t->h.ctx, room, false);
}

void cc_typing_set_enabled(cc_typing *t, bool enabled) {
    if (!t) return;
    cc_mutex_lock(&t->mu);
    t->enabled = enabled;
    if (!enabled) out_stop_locked(t);
    cc_mutex_unlock(&t->mu);
}

void cc_typing_input(cc_typing *t, const char *room_id, bool has_text, uint64_t now_ms) {
    if (!t || !id_ok(room_id)) return;
    char room[ID_MAX];
    lower_copy(room, sizeof room, room_id);
    cc_mutex_lock(&t->mu);
    if (!t->enabled) {
        out_stop_locked(t);
    } else if (!has_text) {
        if (!strcmp(t->active, room)) out_stop_locked(t);
    } else {
        if (t->active[0] && strcmp(t->active, room)) out_stop_locked(t); /* 切会话：先给旧会话发 false */
        if (!t->active[0] || now_ms - t->last_sent >= CC_TYPING_THROTTLE_MS) {
            memcpy(t->active, room, sizeof t->active);
            t->last_sent = now_ms;
            if (t->h.send) t->h.send(t->h.ctx, room, true);
        }
        t->idle_due = now_ms + CC_TYPING_IDLE_MS;
    }
    if (t->timer) cc_cond_broadcast(&t->cv);
    cc_mutex_unlock(&t->mu);
}

void cc_typing_stop(cc_typing *t, const char *room_id) {
    if (!t) return;
    char room[ID_MAX] = "";
    if (room_id) lower_copy(room, sizeof room, room_id);
    cc_mutex_lock(&t->mu);
    if (!room_id || !strcmp(t->active, room)) out_stop_locked(t);
    cc_mutex_unlock(&t->mu);
}

/* ---------------------------------------------------------------- 显示（持 mu） */

static bool prune_locked(cc_typing *t, uint64_t now) {
    size_t k = 0;
    for (size_t i = 0; i < t->n; i++)
        if (t->e[i].expires > now) t->e[k++] = t->e[i];
    bool changed = k != t->n;
    t->n = k;
    return changed;
}

static void changed_cb(cc_typing *t) {
    if (t->h.changed) t->h.changed(t->h.ctx);
}

bool cc_typing_on_event(cc_typing *t, const char *text, size_t len, uint64_t now_ms) {
    if (!t || !text) return false;
    cj_doc *d = cj_read(text, len, NULL);
    cj_val *root = d ? cj_doc_get_root(d) : NULL;
    if (!cj_is_obj(root)) {
        cj_doc_free(d);
        return false;
    }
    cj_val *rv = cj_obj_get(root, "room_id"), *uv = cj_obj_get(root, "user_id"), *tv = cj_obj_get(root, "is_typing"),
           *ev = cj_obj_get(root, "expires_in_ms");
    char room[ID_MAX] = "", user[ID_MAX] = "";
    bool ok = cj_is_str(rv) && cj_is_str(uv) && cj_is_bool(tv) && id_ok(cj_get_str(rv)) && id_ok(cj_get_str(uv)) &&
              !blank(cj_get_str(rv)) && !blank(cj_get_str(uv));
    bool typing = ok && cj_get_bool(tv);
    int64_t ttl = CC_TYPING_TTL_DEFAULT_MS;
    if (ok) {
        lower_copy(room, sizeof room, cj_get_str(rv));
        lower_copy(user, sizeof user, cj_get_str(uv));
        if (cj_is_num(ev) && cj_get_sint(ev) > 0) ttl = cj_get_sint(ev);
        if (ttl > CC_TYPING_TTL_MAX_MS) ttl = CC_TYPING_TTL_MAX_MS;
    }
    cj_doc_free(d);
    if (!ok) return false;
    char self[ID_MAX] = "";
    if (t->h.self_id) t->h.self_id(t->h.ctx, self, sizeof self);
    if (self[0]) {
        char s2[ID_MAX];
        lower_copy(s2, sizeof s2, self);
        if (!strcmp(s2, user)) return false;
    }
    cc_mutex_lock(&t->mu);
    bool changed = prune_locked(t, now_ms);
    size_t at = t->n;
    for (size_t i = 0; i < t->n; i++)
        if (!strcmp(t->e[i].room, room) && !strcmp(t->e[i].user, user)) {
            at = i;
            break;
        }
    if (!typing) {
        if (at < t->n) {
            memmove(&t->e[at], &t->e[at + 1], (t->n - at - 1) * sizeof t->e[0]);
            t->n--;
            changed = true;
        }
    } else if (at < t->n) { /* 续期：保持原先后 */
        t->e[at].expires = now_ms + (uint64_t)ttl;
    } else {
        if (t->n >= CC_TYPING_MAX_ENTRIES) { /* 丢掉最早到期的 */
            size_t oldest = 0;
            for (size_t i = 1; i < t->n; i++)
                if (t->e[i].expires < t->e[oldest].expires) oldest = i;
            memmove(&t->e[oldest], &t->e[oldest + 1], (t->n - oldest - 1) * sizeof t->e[0]);
            t->n--;
        }
        if (t->n >= t->cap) {
            size_t nc = t->cap ? t->cap * 2 : 16;
            entry *ne = realloc(t->e, nc * sizeof *ne);
            if (ne) {
                t->e = ne;
                t->cap = nc;
            }
        }
        if (t->n < t->cap) {
            entry *x = &t->e[t->n++];
            memcpy(x->room, room, sizeof x->room);
            memcpy(x->user, user, sizeof x->user);
            x->expires = now_ms + (uint64_t)ttl;
            changed = true;
        }
    }
    if (t->timer) cc_cond_broadcast(&t->cv);
    cc_mutex_unlock(&t->mu);
    if (changed) changed_cb(t);
    return changed;
}

bool cc_typing_tick(cc_typing *t, uint64_t now_ms) {
    if (!t) return false;
    cc_mutex_lock(&t->mu);
    bool changed = prune_locked(t, now_ms);
    if (t->active[0] && t->idle_due && now_ms >= t->idle_due) out_stop_locked(t);
    cc_mutex_unlock(&t->mu);
    return changed;
}

bool cc_typing_active(cc_typing *t, const char *room_id, uint64_t now_ms) {
    return cc_typing_users(t, room_id, now_ms, NULL, 0) > 0;
}

size_t cc_typing_users(cc_typing *t, const char *room_id, uint64_t now_ms, char (*out)[CC_TYPING_ID_MAX], size_t n) {
    if (!t || !id_ok(room_id)) return 0;
    char room[ID_MAX];
    lower_copy(room, sizeof room, room_id);
    size_t total = 0;
    cc_mutex_lock(&t->mu);
    for (size_t i = 0; i < t->n; i++) {
        if (strcmp(t->e[i].room, room) || t->e[i].expires <= now_ms) continue;
        if (out && total < n) memcpy(out[total], t->e[i].user, ID_MAX);
        total++;
    }
    cc_mutex_unlock(&t->mu);
    return total;
}

void cc_typing_reconnected(cc_typing *t) {
    if (!t) return;
    cc_mutex_lock(&t->mu);
    out_stop_locked(t);
    bool changed = t->n > 0;
    t->n = 0;
    cc_mutex_unlock(&t->mu);
    if (changed) changed_cb(t);
}

void cc_typing_reset(cc_typing *t) {
    if (!t) return;
    cc_mutex_lock(&t->mu);
    t->active[0] = 0;
    t->last_sent = t->idle_due = 0;
    bool changed = t->n > 0;
    t->n = 0;
    cc_mutex_unlock(&t->mu);
    if (changed) changed_cb(t);
}

void cc_typing_test_active_room(cc_typing *t, char *out, size_t cap) {
    if (!out || !cap) return;
    out[0] = 0;
    if (!t) return;
    cc_mutex_lock(&t->mu);
    strncpy(out, t->active, cap - 1);
    out[cap - 1] = 0;
    cc_mutex_unlock(&t->mu);
}

/* ---------------------------------------------------------------- 定时线程 */

static void timer_main(void *p) {
    cc_typing *t = (cc_typing *)p;
    cc_mutex_lock(&t->mu);
    while (!t->stop) {
        uint64_t now = cc_now_ms(), due = 0;
        for (size_t i = 0; i < t->n; i++)
            if (!due || t->e[i].expires < due) due = t->e[i].expires;
        if (t->active[0] && t->idle_due && (!due || t->idle_due < due)) due = t->idle_due;
        if (!due) {
            cc_cond_wait(&t->cv, &t->mu);
            continue;
        }
        if (now < due) {
            uint64_t w = due - now;
            cc_cond_timedwait(&t->cv, &t->mu, (uint32_t)(w > 60000 ? 60000 : w));
            continue;
        }
        bool changed = prune_locked(t, now);
        if (t->active[0] && t->idle_due && now >= t->idle_due) out_stop_locked(t);
        if (changed) {
            cc_mutex_unlock(&t->mu);
            changed_cb(t);
            cc_mutex_lock(&t->mu);
        }
    }
    cc_mutex_unlock(&t->mu);
}

cc_typing *cc_typing_new(const cc_typing_host *host, bool start_timer) {
    if (!host) return NULL;
    cc_typing *t = calloc(1, sizeof *t);
    if (!t) return NULL;
    t->h = *host;
    t->enabled = true;
    cc_mutex_init(&t->mu);
    cc_cond_init(&t->cv);
    if (start_timer) {
        if (cc_thread_start(&t->thread, timer_main, t) != 0) {
            cc_cond_destroy(&t->cv);
            cc_mutex_destroy(&t->mu);
            free(t);
            return NULL;
        }
        t->timer = true;
    }
    return t;
}

void cc_typing_free(cc_typing *t) {
    if (!t) return;
    if (t->timer) {
        cc_mutex_lock(&t->mu);
        t->stop = true;
        cc_cond_broadcast(&t->cv);
        cc_mutex_unlock(&t->mu);
        cc_thread_join(&t->thread);
    }
    cc_cond_destroy(&t->cv);
    cc_mutex_destroy(&t->mu);
    free(t->e);
    free(t);
}
