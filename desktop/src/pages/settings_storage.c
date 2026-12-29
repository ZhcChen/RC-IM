/* 设置：存储空间与自动下载（022 T050，核心接口 cc_cache_stats / cc_cache_clear / 偏好 auto_dl*）。
 * 参照 iOS：存储页按类别列出占用，点一类清除（先确认）、底部“清除全部缓存”；自动下载页按 图片 / 语音 / 视频 / 文件 × 私聊 / 群聊
 * 开关，外加单个附件的大小上限。两页由 settings.c 在打开设置时登记（settings_storage_register），入口挂在“数据与存储”页底部。
 * 清理不会删除聊天记录、用户另存为或下载到下载目录的文件（核心保证）。只在界面线程使用。 */
#include "settings_internal.h"
#include "bridge_settings.h"
#include "i18n/i18n.h"
#include "theme/palette.h"
#include "theme/typography.h"
#include "ui/controls.h"
#include "ui/imgcache.h"
#include "ui/overlay.h"
#include "ui/widgets.h"

#include <stdio.h>
#include <string.h>

enum { TAG_STORAGE_CONFIRM = 744 };

static unsigned pend_mask;   /* 确认框里的待清理类别 */
static unsigned clear_mask;  /* 已提交、还没出结果的清理类别 */
static char pend_name[160];  /* 待清理类别名；空 = 全部 */
static bool pend_wait;       /* 点了清理，正在重新统计，等拿到实时大小再弹确认框 */

typedef struct { const char *icon; int label, sub; unsigned bit; } cat_def;
static const cat_def CATS[6] = {
    { "image", I18N_v4StorageImages, I18N_v4StorageImagesSub, CC_CACHE_IMAGES },
    { "file", I18N_v4StorageDownloads, I18N_v4StorageDownloadsSub, CC_CACHE_DOWNLOADS },
    { "mic", I18N_v4StorageMedia, I18N_v4StorageMediaSub, CC_CACHE_MEDIA },
    { "sticker", I18N_v4StorageStickers, I18N_v4StorageStickersSub, CC_CACHE_STICKERS },
    { "translate", I18N_v4StorageAsrModels, I18N_v4StorageAsrModelsSub, CC_CACHE_ASR },
    { "data", I18N_v4StorageOther, I18N_v4StorageOtherSub, CC_CACHE_OTHER },
};

static uint64_t cat_bytes(const bridge_storage *s, int i) {
    if (!s) return 0;
    switch (i) {
    case 0: return s->images;
    case 1: return s->downloads;
    case 2: return s->media;
    case 3: return s->stickers;
    case 4: return s->asr;
    default: return s->other;
    }
}

/* 点清理：先强制重新统计，拿到实时大小再弹确认框（框里的大小不是点击前的旧统计） */
static void ask_clear(unsigned mask, const char *name) {
    pend_mask = mask;
    snprintf(pend_name, sizeof pend_name, "%s", name ? name : "");
    pend_wait = true;
    bridge_storage_refresh(g_ui.b, true);
}
static void open_clear_dialog(const bridge_storage *st) {
    uint64_t bytes = 0;
    if (st) {
        if (pend_mask == CC_CACHE_ALL) bytes = st->total;
        else
            for (int i = 0; i < 6; i++)
                if (pend_mask & CATS[i].bit) bytes += cat_bytes(st, i);
    }
    char sz[32], body[400], title[160];
    const char *name = pend_name[0] ? pend_name : NULL;
    bset_format_bytes(bytes, sz, sizeof sz);
    if (name) {
        TRF(body, v4StorageClearBody, UI_ARG_STR("name", name), UI_ARG_STR("size", sz));
        snprintf(title, sizeof title, "%s", TR(v4StorageClearTitle));
    } else {
        TRF(body, v4StorageClearAllBody, UI_ARG_STR("size", sz));
        snprintf(title, sizeof title, "%s", TR(v4StorageClearAll));
    }
    overlay_dialog(TAG_STORAGE_CONFIRM, &(ov_dialog){ .title = title, .body = body, .ok = TR(v4StorageClear), .icon = "trash", .danger = true });
}

void set_build_storage(cui_ctx *ui) {
    bridge *b = g_ui.b;
    bridge_storage_refresh(b, false);
    if (pend_wait && bridge_storage_state(b) != BRIDGE_PK_LOADING) {   /* 重新统计结束（成功或失败都用手上最新的数）：弹确认框 */
        pend_wait = false;
        open_clear_dialog(bridge_storage_get(b));
    }
    ov_result res;
    while (overlay_take_tag(TAG_STORAGE_CONFIRM, &res))
        if (res.id == OV_DLG_OK && pend_mask && bridge_storage_clear(b, pend_mask)) clear_mask = pend_mask;
    bool ok;
    uint64_t freed;
    if (bridge_storage_take_result(b, &ok, &freed)) {
        char sz[32], msg[160];
        if (ok) {
            if (clear_mask & (CC_CACHE_IMAGES | CC_CACHE_STICKERS)) imgcache_retry_failed();   /* 已打开的聊天里没加载出来的图重新请求 */
            bset_format_bytes(freed, sz, sizeof sz);
            TRF(msg, v4StorageFreed, UI_ARG_STR("size", sz));
            overlay_toast(msg, 0);
        } else overlay_toast(TR(v4StorageFailed), 0);
    }
    const bridge_storage *st = bridge_storage_get(b);
    bool clearing = bridge_storage_clearing(b);
    int state = bridge_storage_state(b);
    set_sec(ui, TR(v4StorageUsed));
    char tot[32];
    if (st) bset_format_bytes(st->total, tot, sizeof tot);
    else snprintf(tot, sizeof tot, "%s", state == BRIDGE_PK_FAILED ? "—" : "…");   /* 读取失败：占位破折号，不让总用量一直显示加载中 */
    cui_row(ui, .width = CUI_FILL, .pad_left = 22, .pad_right = 22, .pad_bottom = 8) {
        cui_text_ex(ui, tot, &(cui_text_opts){ .font = F_SEMI, .size = 28, .color = P.text, .width = CUI_FILL });
    }
    set_dbg_put("st-total", cui_last_rect(ui));
    set_hint(ui, clearing ? TR(v4StorageClearing) : " ");   /* 提示行始终占位：清理开始 / 结束不挤动下面的行 */
    if (state == BRIDGE_PK_FAILED && !clearing) {
        set_hint(ui, TR(v4StorageLoadFailed));
        cui_row(ui, .width = CUI_FILL, .pad_left = 22, .pad_right = 22, .pad_bottom = 6) {
            if (set_btn(ui, "btn:st-retry", TR(meRetry), NULL, UI_BTN_TEXT, false)) bridge_storage_refresh(b, true);
        }
    }
    set_gap(ui);
    char id[24], val[32];
    for (int i = 0; i < 6; i++) {
        uint64_t n = cat_bytes(st, i);
        bset_format_bytes(n, val, sizeof val);
        snprintf(id, sizeof id, "row:st%d", i);
        if (set_row(ui, id, &(set_row_opts){ .icon = CATS[i].icon, .label = ui_tr((ui_msg_id)CATS[i].label), .sub = ui_tr((ui_msg_id)CATS[i].sub),
                                             .value = st ? val : state == BRIDGE_PK_FAILED ? "—" : NULL, .disabled = !st || n == 0 || clearing || pend_wait }))
            ask_clear(CATS[i].bit, ui_tr((ui_msg_id)CATS[i].label));
    }
    set_gap(ui);
    if (set_row(ui, "row:stall", &(set_row_opts){ .icon = "trash", .label = TR(v4StorageClearAll), .danger = true,
                                                  .disabled = !st || st->total == 0 || clearing || pend_wait }))
        ask_clear(CC_CACHE_ALL, NULL);
    set_hint(ui, TR(v4StorageNote));
}

/* ------------------------------------------------------------------ 自动下载 */

static const int MAX_MB[5] = { 5, 10, 20, 50, 0 };   /* 0 = 不限 */

void set_build_autodl(cui_ctx *ui) {
    const cc_app_prefs *p = &g_ui.rt->prefs;
    static const int NAMES[4] = { I18N_v4AutoDlImage, I18N_v4AutoDlVoice, I18N_v4AutoDlVideo, I18N_v4AutoDlFile };
    set_hint(ui, TR(v4AutoDlHint));
    char id[24];
    for (int t = 0; t < 4; t++) {
        set_sec(ui, ui_tr((ui_msg_id)NAMES[t]));
        cui_column(ui, .width = CUI_FILL, .pad_left = 12, .pad_right = 12) {
            for (int g = 0; g < 2; g++) {
                bool on = p->auto_dl[t][g];
                snprintf(id, sizeof id, "ad%d%d", t, g);
                if (ui_switch_row(ui, id, g ? TR(v4AutoDlGroup) : TR(v4AutoDlPrivate), &on, false)) {
                    cc_app_prefs np = *p;
                    np.auto_dl[t][g] = on;
                    router_set_prefs(g_ui.rt, &np, false);
                }
                set_dbg_put(id, cui_last_rect(ui));
            }
        }
    }
    set_gap(ui);
    set_sec(ui, TR(v4AutoDlMax));
    char items_buf[5][32];
    const char *items[5];
    int idx = -1;
    for (int i = 0; i < 5; i++) {
        if (MAX_MB[i]) TRF(items_buf[i], v4AutoDlMaxValue, UI_ARG_INT("mb", MAX_MB[i]));
        else snprintf(items_buf[i], sizeof items_buf[i], "%s", TR(v4AutoDlNoLimit));
        items[i] = items_buf[i];
        if (MAX_MB[i] == p->auto_dl_max_mb) idx = i;
    }
    int sel = idx;
    cui_row(ui, .width = CUI_FILL, .pad_left = 22, .pad_right = 22, .pad_bottom = 4) {
        if (ui_segmented(ui, "admax", items, 5, &sel, NULL, CUI_FILL) && sel >= 0 && sel < 5) {
            cc_app_prefs np = *p;
            np.auto_dl_max_mb = MAX_MB[sel];
            router_set_prefs(g_ui.rt, &np, false);
        }
        set_dbg_put("admax", cui_last_rect(ui));
    }
    set_hint(ui, TR(v4AutoDlMaxHint));
}

/* ------------------------------------------------------------------ 登记与入口 */

void settings_storage_register(void) {
    if (!page_settings_registered(SET_STORAGE)) page_settings_register(SET_STORAGE, I18N_v4SetStorage, set_build_storage);
    if (!page_settings_registered(SET_AUTODL)) page_settings_register(SET_AUTODL, I18N_v4SetAutoDownload, set_build_autodl);
}

/* 挂在“数据与存储”页底部 */
void set_build_storage_links(cui_ctx *ui) {
    settings_storage_register();
    set_gap(ui);
    const bridge_storage *st = bridge_storage_get(g_ui.b);
    char val[32];
    if (st) bset_format_bytes(st->total, val, sizeof val);
    if (bridge_storage_supported(g_ui.b) &&
        set_row(ui, "row:storage", &(set_row_opts){ .icon = "data", .label = TR(v4SetStorage), .value = st ? val : NULL, .chevron = true }))
        page_settings_push(SET_STORAGE);
    if (set_row(ui, "row:autodl", &(set_row_opts){ .icon = "download", .label = TR(v4SetAutoDownload), .chevron = true }))
        page_settings_push(SET_AUTODL);
}
