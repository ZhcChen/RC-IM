/* 编译版本与账号权益策略（022 T017），规则见 policy.h。 */
#include "policy.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "model_json.h"
#include "utf8.h"

#ifndef CHATLY_EDITION
#define CHATLY_EDITION "normal"
#endif

/* ---------------------------------------------------------------- 编译版本 */

int cc_policy_edition_parse(const char *name) {
    if (!name) return -1;
    while (*name && isspace((unsigned char)*name)) name++;
    size_t n = strlen(name);
    while (n && isspace((unsigned char)name[n - 1])) n--;
    char low[8];
    if (n == 0 || n >= sizeof low) return -1;
    for (size_t i = 0; i < n; i++) low[i] = (char)tolower((unsigned char)name[i]);
    low[n] = 0;
    if (strcmp(low, "normal") == 0) return CC_EDITION_NORMAL;
    if (strcmp(low, "zh") == 0) return CC_EDITION_ZH;
    if (strcmp(low, "es") == 0) return CC_EDITION_ES;
    return -1;
}

int cc_edition_from_name(const char *name) { return cc_policy_edition_parse(name); }

const char *cc_build_edition(void) { return CHATLY_EDITION; }

/* 差异只有语言规则与包名尾缀（desktop-macos AppEditionPolicy；中文特供能力读权益，X-App-Lang 按界面语言，见 api.h） */
void cc_edition_policy_for(int edition, cc_edition_policy *out) {
    if (!out) return;
    memset(out, 0, sizeof *out);
    if (edition != CC_EDITION_ZH && edition != CC_EDITION_ES) edition = CC_EDITION_NORMAL;
    out->edition = edition;
    snprintf(out->name, sizeof out->name, "%s", edition == CC_EDITION_ZH ? "zh" : edition == CC_EDITION_ES ? "es" : "normal");
    out->language_switch = edition != CC_EDITION_ES;
    out->language_fixed_es = edition == CC_EDITION_ES;
    snprintf(out->default_language, sizeof out->default_language, "%s", edition == CC_EDITION_ES ? "es" : "");
    snprintf(out->fallback_language, sizeof out->fallback_language, "%s", edition == CC_EDITION_ZH ? "zh-Hans" : "es");
    snprintf(out->package_suffix, sizeof out->package_suffix, "%s",
             edition == CC_EDITION_ZH ? "-中文特供版" : edition == CC_EDITION_ES ? "-西语固定版" : "");
}

/* ---------------------------------------------------------------- 权益解析 */

#define KEY_SEND_TRANSLATION "msg.send_translation"
#define KEY_DEFAULT_PAIR "msg.send_translation.default_pair"
#define KEY_RECEIVE_DEFAULT "msg.receive_auto_translate_default"
#define KEY_TRANSLATION_ZH "i18n.translation_zh"
#define KEY_VIEW_RECALLED "msg.view_recalled"
#define KEY_PEER_HISTORY "chat.peer_history_view"
#define KEY_CONVERSION_STATS "contacts.request_conversion_stats" /* 已废弃（011 T038）：认识但不读 */

void cc_policy_ent_none(cc_ent *out) {
    memset(out, 0, sizeof *out);
    out->send_translation = CC_SEND_TR_OFF;
}

/* 布尔：只认 JSON true/false（不把 "true" 字符串当布尔，同 Swift boolValueStrict）；缺省或 null 为 false 且不算坏值 */
static bool ent_bool(const cj_val *v, int *bad) {
    if (!v || cj_is_null(v)) return false;
    if (cj_is_bool(v)) return cj_get_bool(v);
    (*bad)++;
    return false;
}

static bool pair_lang(const cj_val *v, char out[4]) {
    if (!cj_is_str(v)) return false;
    const char *s = cj_get_str(v);
    if (strcmp(s, "zh") != 0 && strcmp(s, "en") != 0 && strcmp(s, "es") != 0) return false;
    snprintf(out, 4, "%s", s);
    return true;
}

/* RFC 3339 时间：null 或缺省返回 0；其他写法不认识返回 -1 */
static int64_t ent_time(const cj_val *v) {
    if (!v || cj_is_null(v)) return 0;
    if (!cj_is_str(v)) return -1;
    int64_t ms = cc_parse_time_ms(cj_get_str(v));
    return ms > 0 ? ms : -1;
}

/* plans[] 的一项（023 T006）：code 须是 1–63 字节的字符串；name 不是字符串按空串、超长按 UTF-8 截断；
 * expires_at 为 null 或缺省是长期，不是合法时间的整项跳过（不把看不懂的到期当长期）；starts_at 不合法记 0。
 * 到期换算同 next_change_at（base 为服务端时间或本机墙上时钟）。 */
static void ent_plan(const cj_val *p, int64_t base, uint64_t now_mono_ms, cc_ent *e) {
    cj_val *code = cj_is_obj(p) ? cj_obj_get(p, "code") : NULL;
    if (!cj_is_str(code) || cj_get_len(code) == 0 || cj_get_len(code) >= sizeof e->plan_list[0].s.code) return;
    int64_t exp = ent_time(cj_obj_get(p, "expires_at"));
    if (exp < 0) return;
    int64_t start = ent_time(cj_obj_get(p, "starts_at"));
    e->plan_total++;
    if (e->nplan >= CC_SUBSCRIPTIONS_MAX) return;
    cc_ent_plan *o = &e->plan_list[e->nplan++];
    memset(o, 0, sizeof *o);
    memcpy(o->s.code, cj_get_str(code), cj_get_len(code) + 1);
    cj_val *name = cj_obj_get(p, "name");
    if (cj_is_str(name))
        cc_utf8_safe_prefix((const uint8_t *)cj_get_str(name), cj_get_len(name), sizeof o->s.name - 1, o->s.name);
    o->s.starts_at_ms = start > 0 ? start : 0;
    o->s.permanent = exp == 0;
    o->s.expires_at_ms = exp;
    if (exp > 0) {
        int64_t left = exp - base;
        o->expires_mono_ms = left > 0 ? now_mono_ms + (uint64_t)left : now_mono_ms;
    }
}

int cc_policy_ent_parse(const cj_val *data, uint64_t now_mono_ms, int64_t now_wall_ms, cc_ent *out) {
    cc_policy_ent_none(out);
    cj_val *ent = cj_is_obj(data) ? cj_obj_get(data, "entitlements") : NULL;
    if (!cj_is_obj(ent)) return CC_ERR_FORMAT;
    int64_t next = ent_time(cj_obj_get(data, "next_change_at"));
    if (next < 0) return CC_ERR_FORMAT;
    int64_t server_now = ent_time(cj_obj_get(data, "server_time")); /* 不合法只是不用它换算 */

    cc_ent e;
    cc_policy_ent_none(&e);
    e.known = true;
    cj_val *ver = cj_obj_get(data, "version");
    if (cj_is_str(ver) && cj_get_len(ver) < sizeof e.version) snprintf(e.version, sizeof e.version, "%s", cj_get_str(ver));
    e.view_recalled = ent_bool(cj_obj_get(ent, KEY_VIEW_RECALLED), &e.bad_values);
    e.peer_history_view = ent_bool(cj_obj_get(ent, KEY_PEER_HISTORY), &e.bad_values);
    e.receive_auto_translate_default = ent_bool(cj_obj_get(ent, KEY_RECEIVE_DEFAULT), &e.bad_values);
    e.translation_zh = ent_bool(cj_obj_get(ent, KEY_TRANSLATION_ZH), &e.bad_values);
    cj_val *tier = cj_obj_get(ent, KEY_SEND_TRANSLATION);
    if (cj_is_str(tier) && strcmp(cj_get_str(tier), "optional") == 0) e.send_translation = CC_SEND_TR_OPTIONAL;
    else if (cj_is_str(tier) && strcmp(cj_get_str(tier), "forced") == 0) e.send_translation = CC_SEND_TR_FORCED;
    else if (tier && !cj_is_null(tier) && !(cj_is_str(tier) && strcmp(cj_get_str(tier), "off") == 0)) e.bad_values++;
    cj_val *pair = cj_obj_get(ent, KEY_DEFAULT_PAIR);
    if (cj_is_obj(pair) && pair_lang(cj_obj_get(pair, "source"), e.pair_source) &&
        pair_lang(cj_obj_get(pair, "target"), e.pair_target) && strcmp(e.pair_source, e.pair_target) != 0) {
        e.has_pair = true;
    } else {
        e.pair_source[0] = e.pair_target[0] = 0;
        if (pair && !cj_is_null(pair)) e.bad_values++;
    }
    for (size_t i = 0; i < cj_obj_size(ent); i++) {
        const char *k = cj_get_str(cj_obj_key_at(ent, i));
        if (strcmp(k, KEY_SEND_TRANSLATION) && strcmp(k, KEY_DEFAULT_PAIR) && strcmp(k, KEY_RECEIVE_DEFAULT) &&
            strcmp(k, KEY_TRANSLATION_ZH) && strcmp(k, KEY_VIEW_RECALLED) && strcmp(k, KEY_PEER_HISTORY) &&
            strcmp(k, KEY_CONVERSION_STATS))
            e.unknown_keys++;
    }
    cj_val *plans = cj_obj_get(data, "plans");
    e.plans = cj_is_arr(plans) ? (int)cj_arr_size(plans) : 0;
    int64_t base = server_now > 0 ? server_now : now_wall_ms;
    for (int i = 0; i < e.plans; i++) ent_plan(cj_arr_get(plans, (size_t)i), base, now_mono_ms, &e);
    e.next_change_at_ms = next;
    if (next > 0) {
        int64_t left = next - base;
        e.has_expiry = true;
        e.expires_mono_ms = left > 0 ? now_mono_ms + (uint64_t)left : now_mono_ms;
    }
    *out = e;
    return 0;
}

bool cc_policy_ent_expired(const cc_ent *e, uint64_t now_mono_ms) {
    return !e->known || (e->has_expiry && now_mono_ms >= e->expires_mono_ms);
}

uint32_t cc_policy_features(const cc_ent *e, uint64_t now_mono_ms) {
    if (cc_policy_ent_expired(e, now_mono_ms)) return 0;
    uint32_t f = 0;
    if (e->view_recalled) f |= 1u << CC_FEAT_VIEW_RECALLED;
    if (e->peer_history_view) f |= 1u << CC_FEAT_PEER_HISTORY_VIEW;
    if (e->view_recalled || e->peer_history_view) f |= 1u << CC_FEAT_RETAINS_DELETED;
    if (e->send_translation != CC_SEND_TR_OFF) f |= 1u << CC_FEAT_SEND_TRANSLATION;
    if (e->send_translation == CC_SEND_TR_FORCED) f |= 1u << CC_FEAT_SEND_TRANSLATION_LOCKED;
    if (e->receive_auto_translate_default) f |= 1u << CC_FEAT_RECEIVE_AUTO_TRANSLATE_DEFAULT;
    if (e->translation_zh) f |= 1u << CC_FEAT_TRANSLATION_ZH;
    if (e->send_translation != CC_SEND_TR_OFF || e->receive_auto_translate_default || e->translation_zh)
        f |= 1u << CC_FEAT_AUTO_TRANSLATE_SETTINGS;
    return f;
}

bool cc_policy_ent_same(const cc_ent *a, const cc_ent *b) {
    return a->known == b->known && strcmp(a->version, b->version) == 0 && a->view_recalled == b->view_recalled &&
           a->peer_history_view == b->peer_history_view && a->send_translation == b->send_translation &&
           a->has_pair == b->has_pair && strcmp(a->pair_source, b->pair_source) == 0 &&
           strcmp(a->pair_target, b->pair_target) == 0 &&
           a->receive_auto_translate_default == b->receive_auto_translate_default &&
           a->translation_zh == b->translation_zh && a->next_change_at_ms == b->next_change_at_ms && a->plans == b->plans &&
           cc_policy_plans_same(a, b);
}

bool cc_policy_plans_same(const cc_ent *a, const cc_ent *b) {
    if (a->known != b->known || a->nplan != b->nplan || a->plan_total != b->plan_total) return false;
    for (int i = 0; i < a->nplan; i++) {
        const cc_subscription *x = &a->plan_list[i].s, *y = &b->plan_list[i].s;
        if (strcmp(x->code, y->code) != 0 || strcmp(x->name, y->name) != 0 || x->permanent != y->permanent ||
            x->expires_at_ms != y->expires_at_ms || x->starts_at_ms != y->starts_at_ms)
            return false;
    }
    return true;
}

void cc_policy_subscriptions(const cc_ent *e, uint64_t now_mono_ms, cc_subscriptions *out) {
    memset(out, 0, sizeof *out);
    if (cc_policy_ent_expired(e, now_mono_ms)) return;
    out->known = true;
    out->total = e->plan_total;
    for (int i = 0; i < e->nplan; i++) {
        const cc_ent_plan *p = &e->plan_list[i];
        if (!p->s.permanent && now_mono_ms >= p->expires_mono_ms) continue; /* 本机判定已到期：不列出 */
        out->items[out->count++] = p->s;
    }
}

/* ---------------------------------------------------------------- 原文保留与擦除 */

bool cc_policy_retains(uint32_t features, int64_t reason) {
    bool vr = (features >> CC_FEAT_VIEW_RECALLED) & 1u, ph = (features >> CC_FEAT_PEER_HISTORY_VIEW) & 1u;
    switch (reason) {
    case 0:
    case CC_DEL_RECALLED: return vr;
    case CC_DEL_DELETED_FOR_BOTH: return vr || ph;
    case CC_DEL_HISTORY_CLEARED: return ph;
    default: return false; /* 管理员撤回、删号清除、其他与以后新增的原因：不保留（fail closed） */
    }
}

static bool blank_str(const cj_val *v) {
    if (!cj_is_str(v)) return true;
    for (const char *s = cj_get_str(v); *s; s++)
        if (!isspace((unsigned char)*s)) return false;
    return true;
}

static bool nonempty(const cj_val *v) {
    if (!v || cj_is_null(v)) return false;
    if (cj_is_arr(v) || cj_is_obj(v)) return cj_get_len(v) > 0;
    if (cj_is_str(v)) return cj_get_len(v) > 0;
    return true;
}

/* 删除原因：整数或纯数字串；缺省 0；其他写法按“其他”（6，不保留） */
static int64_t del_reason(const cj_val *v) {
    if (!v || cj_is_null(v)) return 0;
    if (cj_is_int(v)) return cj_get_sint(v);
    if (cj_is_str(v)) {
        const char *s = cj_get_str(v);
        if (*s && strspn(s, "0123456789") == strlen(s) && strlen(s) < 6) return atoi(s);
    }
    return CC_DEL_OTHER;
}

int cc_policy_scrub_message(const char *json, size_t len, uint32_t features, char **out, size_t *out_len) {
    *out = NULL;
    if (out_len) *out_len = 0;
    cj_err err = { 0 };
    cj_doc *d = cj_read(json, len, &err);
    cj_val *root = cj_doc_get_root(d);
    if (!d) return err.msg == cj_err_nomem ? CC_ERR_NOMEM : CC_ERR_FORMAT;
    if (!cj_is_obj(root)) {
        cj_doc_free(d);
        return CC_ERR_FORMAT;
    }
    cj_val *del = cj_obj_get(root, "is_deleted");
    if (!cj_is_bool(del) || !cj_get_bool(del)) {
        cj_doc_free(d);
        return 0;
    }
    bool has_content = !blank_str(cj_obj_get(root, "content")) || nonempty(cj_obj_get(root, "parts")) ||
                       nonempty(cj_obj_get(root, "attachments")) || nonempty(cj_obj_get(root, "encrypted_content")) ||
                       nonempty(cj_obj_get(root, "encryption_metadata"));
    cj_val *admin = cj_obj_get(root, "recalled_by_admin");
    bool by_admin = cj_is_bool(admin) && cj_get_bool(admin);
    int64_t reason = del_reason(cj_obj_get(root, "deleted_reason"));
    if (!has_content || (!by_admin && reason != CC_DEL_RECALLED_BY_ADMIN && cc_policy_retains(features, reason))) {
        cj_doc_free(d);
        return 0;
    }
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    /* 要擦的字段（含重复键）一律不按原值写出：content、parts、is_pinned 在末尾各写一次 */
    for (size_t i = 0; i < cj_obj_size(root); i++) {
        const char *k = cj_get_str(cj_obj_key_at(root, i));
        if (strcmp(k, "attachments") == 0 || strcmp(k, "encrypted_content") == 0 || strcmp(k, "encryption_metadata") == 0 ||
            strcmp(k, "content") == 0 || strcmp(k, "parts") == 0 || strcmp(k, "is_pinned") == 0)
            continue;
        cj_w_key(&w, k);
        cj_w_val(&w, cj_obj_val_at(root, i));
    }
    cj_w_key(&w, "content");
    cj_w_str(&w, "");
    cj_w_key(&w, "parts");
    cj_w_arr_begin(&w);
    cj_w_arr_end(&w);
    cj_w_key(&w, "is_pinned");
    cj_w_bool(&w, false);
    cj_w_obj_end(&w);
    cj_doc_free(d);
    *out = cj_w_finish(&w, out_len);
    return *out ? 1 : CC_ERR_NOMEM;
}

int cc_policy_scrub_chat_preview(const char *json, size_t len, char **out, size_t *out_len) {
    *out = NULL;
    if (out_len) *out_len = 0;
    cj_err err = { 0 };
    cj_doc *d = cj_read(json, len, &err);
    cj_val *root = cj_doc_get_root(d);
    if (!d) return err.msg == cj_err_nomem ? CC_ERR_NOMEM : CC_ERR_FORMAT;
    cj_val *lm = cj_is_obj(root) ? cj_obj_get(root, "last_message") : NULL;
    if (!cj_is_obj(lm)) {
        int rc = cj_is_obj(root) ? 0 : CC_ERR_FORMAT; /* 释放前判断：root 属于 d */
        cj_doc_free(d);
        return rc;
    }
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    for (size_t i = 0; i < cj_obj_size(root); i++) {
        const char *k = cj_get_str(cj_obj_key_at(root, i));
        if (strcmp(k, "last_message") == 0) continue; /* 重复键也不按原值写出 */
        cj_w_key(&w, k);
        cj_w_val(&w, cj_obj_val_at(root, i));
    }
    cj_w_key(&w, "last_message");
    cj_w_obj_begin(&w);
    for (size_t j = 0; j < cj_obj_size(lm); j++) {
        const char *lk = cj_get_str(cj_obj_key_at(lm, j));
        if (strcmp(lk, "content") == 0 || strcmp(lk, "retained_purged") == 0 || strcmp(lk, "encrypted_content") == 0 ||
            strcmp(lk, "encryption_metadata") == 0)
            continue;
        cj_w_key(&w, lk);
        cj_w_val(&w, cj_obj_val_at(lm, j));
    }
    cj_w_key(&w, "content");
    cj_w_str(&w, "");
    cj_w_key(&w, "retained_purged");
    cj_w_bool(&w, true);
    cj_w_obj_end(&w);
    cj_w_obj_end(&w);
    cj_doc_free(d);
    *out = cj_w_finish(&w, out_len);
    return *out ? 1 : CC_ERR_NOMEM;
}
