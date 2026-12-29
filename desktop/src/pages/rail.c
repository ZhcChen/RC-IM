/* 分组栏：菜单、分组（全部 / 私聊 / 群组 / 未读 / 客户 / 归档，之后是服务端自定义分组，022 T022）、设置。
 * 设置页（T040 起）接入前，“设置”打开应用菜单：主题（跟随系统 / 浅色 / 深色）、主色、语言、网络诊断、退出登录（022 T020/T021）。 */
#include "pages.h"
#include "bridge_friends.h"
#include "bridge_groups.h"
#include "platform/platform_shell.h"
#include "theme/v4_tokens.h"
#include "i18n/i18n.h"
#include "theme/palette.h"
#include "theme/typography.h"
#include "ui/geom.h"
#include "ui/icon.h"
#include "ui/text.h"

#include <stdio.h>
#include <string.h>

static const char *FOLDER_ICON[F_COUNT] = { "chats", "user", "users", "bell", "star", "archive" };

static const char *folder_label(int f) {
    switch (f) {
    case F_ALL: return TR(chatFilterAll);
    case F_PRIVATE: return TR(v4FolderPrivate);
    case F_GROUP: return TR(v4FolderGroups);
    case F_UNREAD: return TR(v4FolderTypeUnread);
    case F_CUSTOMER: return TR(v4FolderCustomers);
    default: return TR(v4FolderArchive);
    }
}

typedef struct { cui_vec2 mouse; bool hovered; } hover_data;
enum { RAIL_SETTINGS = 1000 };

static cui_rect rail_btn_rect(int i, float h) {
    if (i < 0) return RECT(4, 8, 68, 39);                       /* 菜单 */
    if (i == RAIL_SETTINGS) return RECT(4, h - 8 - 58, 68, 58); /* 设置 */
    return RECT(4, 49 + i * 60, 68, 58);
}

/* 槽位 → 分组编号：先内置分组，再按 position 排好的自定义分组（放得下几个显示几个，不盖住“设置”） */
static int slot_count(float h) {
    int fit = (int)((h - 8 - 58 - 49) / 60);
    int n = F_COUNT + bridge_chat_list(g_ui.b)->nfolders;
    return MAX(F_COUNT, MIN(n, fit));
}
static int slot_folder(int i) { return i < F_COUNT ? i : F_CUSTOM0 + (i - F_COUNT); }

static void paint_rail(cui_ctx *ui, cui_rect r, void *user) {
    hover_data *hd = user;
    cui_draw_rect(ui, r, CUI_CORNERS(0), P.bg2);
    cui_draw_rect(ui, RECT(r.x + r.w - 1, r.y, 1, r.h), CUI_CORNERS(0), P.sep);
    int nslot = slot_count(r.h);
    for (int i = -1; i <= nslot; i++) {
        int slot = i == nslot ? RAIL_SETTINGS : i;
        cui_rect b = rail_btn_rect(slot, r.h);
        cui_rect br = RECT(r.x + b.x, r.y + b.y, b.w, b.h);
        int f = slot >= 0 && slot != RAIL_SETTINGS ? slot_folder(slot) : -1;
        bool active = f >= 0 && chat_list_folder_active(f);
        if (hd->hovered && in_rect(hd->mouse, b) && !active) cui_draw_rect(ui, br, CUI_CORNERS(12), P.rail_hover);
        cui_color col = active ? P.accent : P.icon;
        if (i < 0) {
            icon_at(ui, "menu", br.x + 22, br.y + 8, 24, col);
            /* 待处理好友申请（022 T040）与群邀请（022 T041）：菜单按钮红点 */
            int pend = bridge_friend_requests_pending(g_ui.b) + bridge_group_invitations_pending(g_ui.b);
            if (pend > 0) {
                cui_draw_circle(ui, V2(br.x + 22 + 23, br.y + 10), 6, P.bg2);
                cui_draw_circle(ui, V2(br.x + 22 + 23, br.y + 10), 4.5f, P.danger);
            }
            continue;
        }
        const char *ic = slot == RAIL_SETTINGS ? "settings" : f < F_COUNT ? FOLDER_ICON[f] : "folder";
        const char *label = slot == RAIL_SETTINGS ? TR(navSettings) : f < F_COUNT ? folder_label(f) : chat_list_folder_name(f);
        icon_at(ui, ic, br.x + 22, br.y + 8, 24, col);
        float lw = MIN(text_w(ui, F_REG, 11.5f, label, -1), b.w - 4);
        draw_line_ell(ui, F_REG, 11.5f, br.x + (b.w - lw) * 0.5f, br.y + 35, 16, col, label, b.w - 4);
        int n = f >= 0 ? chat_list_folder_badge(f) : 0;
        if (n > 0) {
            char t[16];
            snprintf(t, sizeof t, "%d", n);
            float tw = text_w(ui, F_SEMI, 10.5f, t, -1);
            float w = MAX(16.0f, tw + 8);
            float bx = br.x + 22 + 18, by = br.y + 2;
            cui_draw_rect(ui, RECT(bx - 2, by - 2, w + 4, 20), CUI_CORNERS(10), P.bg2);   /* 2px 描边环 */
            cui_draw_rect(ui, RECT(bx, by, w, 16), CUI_CORNERS(8), (active || f == F_UNREAD) ? P.accent : P.badge_muted);
            draw_str(ui, F_SEMI, 10.5f, bx + (w - tw) * 0.5f, by, 16, CUI_RGB(0xffffff), t, -1);
        }
    }
}

/* ---- 应用菜单 ---- */
enum { MI_THEME = 10, MI_ACCENT = 20, MI_LANG = 40, MI_NETDIAG = 60, MI_LOGOUT = 61, MI_FAVORITES = 62, MI_SETTINGS = 63, MI_FOLDERS = 64, MI_NEW_INSTANCE = 65 };
enum { RM_EDIT = 1, RM_MANAGE };   /* 分组栏右键菜单 */
static char rail_menu_folder[128];   /* 右键菜单针对的自定义分组 id（空 = 内置分组） */
static const ui_msg_id ACCENT_KEYS[V4_ACCENT_COUNT] = { I18N_v4AccentTelegram, I18N_v4AccentChatly, I18N_v4AccentViolet,
                                                         I18N_v4AccentPink, I18N_v4AccentOrange, I18N_v4AccentGreen,
                                                         I18N_v4AccentIndigo, I18N_v4AccentRose, I18N_v4AccentGraphite };

static const char *LANG_TAGS[UI_LANG_COUNT] = { "en", "es", "de", "fr", "ja", "ru", "hi", "zh-Hans", "zh-Hant" };

const char *app_lang_tag(int id) { return id >= 1 && id <= UI_LANG_COUNT ? LANG_TAGS[id - 1] : ""; }

int app_lang_menu(ov_item *it, int cap) {
    if (cap < UI_LANG_COUNT + 1) return 0;
    const char *cur = g_ui.rt->prefs.language;
    memset(it, 0, sizeof(ov_item) * (UI_LANG_COUNT + 1));
    it[0] = (ov_item){ .label = TR(mePrefLanguageSystem), .id = 0, .flags = cur[0] ? 0 : OV_ITEM_CHECKED };
    for (int l = 0; l < UI_LANG_COUNT; l++)
        it[1 + l] = (ov_item){ .label = ui_lang_native_name((ui_lang)l), .id = 1 + l,
                               .flags = strcmp(cur, LANG_TAGS[l]) == 0 ? OV_ITEM_CHECKED : 0 };
    return UI_LANG_COUNT + 1;
}

static void open_app_menu(cui_rect anchor) {
    static ov_item theme[3], accent[V4_ACCENT_COUNT], lang[UI_LANG_COUNT + 1], items[12];
    const cc_app_prefs *p = &g_ui.rt->prefs;
    static const int THEMES[3] = { CC_THEME_SYSTEM, CC_THEME_LIGHT, CC_THEME_DARK };
    const char *tl[3] = { TR(mePrefThemeSystem), TR(mePrefThemeLight), TR(mePrefThemeDark) };
    for (int i = 0; i < 3; i++)
        theme[i] = (ov_item){ .label = tl[i], .id = MI_THEME + THEMES[i], .flags = p->theme == THEMES[i] ? OV_ITEM_CHECKED : 0 };
    for (int i = 0; i < V4_ACCENT_COUNT; i++)
        accent[i] = (ov_item){ .label = ui_tr(ACCENT_KEYS[i]), .id = MI_ACCENT + i,
                               .flags = strcmp(p->accent, v4_accents[i].id) == 0 ? OV_ITEM_CHECKED : 0 };
    int nl = app_lang_menu(lang, UI_LANG_COUNT + 1);
    for (int i = 0; i < nl; i++) lang[i].id += MI_LANG;
    int n = 0;
    items[n++] = (ov_item){ .label = TR(navSettings), .icon = "settings", .id = MI_SETTINGS };   /* 设置弹窗（022 T050） */
    items[n++] = (ov_item){ .label = TR(mePrefTheme), .icon = P.dark ? "moon" : "sun", .flags = OV_ITEM_SUBMENU, .sub = theme, .sub_n = 3 };
    items[n++] = (ov_item){ .label = TR(v4AppearanceAccent), .icon = "palette", .flags = OV_ITEM_SUBMENU, .sub = accent, .sub_n = V4_ACCENT_COUNT };
    if (app_lang_switchable())
        items[n++] = (ov_item){ .label = TR(mePrefLanguage), .icon = "globe", .flags = OV_ITEM_SUBMENU, .sub = lang, .sub_n = nl };
    items[n++] = (ov_item){ .label = TR(searchTabFavorites), .icon = "bookmark", .id = MI_FAVORITES };   /* 022 T031 */
    if (bridge_folders_supported(g_ui.b)) items[n++] = (ov_item){ .label = TR(v4SetFolders), .icon = "folder", .id = MI_FOLDERS };
    items[n++] = (ov_item){ .label = TR(netDiagTitle), .icon = "dpNet", .id = MI_NETDIAG };
    if (!g_ui.rt->demo) {
        items[n++] = (ov_item){ .label = TR(v4NewLoginWindow), .icon = "userPlus", .id = MI_NEW_INSTANCE };
        items[n++] = (ov_item){ .flags = OV_ITEM_SEPARATOR };
        items[n++] = (ov_item){ .label = TR(sessionLogout), .icon = "logout", .id = MI_LOGOUT, .flags = OV_ITEM_DANGER };
    }
    overlay_menu_around(TAG_APP_MENU, items, n, anchor, true, OV_ALIGN_START, 220);
}

static void apply_menu_id(int id) {
    router *r = g_ui.rt;
    if (id >= MI_THEME && id <= MI_THEME + CC_THEME_DARK) router_set_theme(r, id - MI_THEME);
    else if (id >= MI_ACCENT && id < MI_ACCENT + V4_ACCENT_COUNT) router_set_accent(r, v4_accents[id - MI_ACCENT].id);
    else if (id >= MI_LANG && id <= MI_LANG + UI_LANG_COUNT) router_set_language(r, app_lang_tag(id - MI_LANG));
    else if (id == MI_NETDIAG) router_diag_open(r, true);
    else if (id == MI_FAVORITES) chat_open_favorites();
    else if (id == MI_SETTINGS) page_settings_open(SET_HOME);
    else if (id == MI_FOLDERS) page_folders_open();
    else if (id == MI_NEW_INSTANCE) (void)plat_open_new_instance();
    else if (id == MI_LOGOUT)
        overlay_dialog(TAG_LOGOUT_CONFIRM, &(ov_dialog){ .title = TR(v4SetLogoutTitle), .body = TR(v4SetLogoutBody),
                                                         .ok = TR(sessionLogout), .icon = "logout", .danger = true });
}

void rail_take_results(cui_ctx *ui) {
    (void)ui;
    ov_result res;
    while (overlay_take_tag(TAG_APP_MENU, &res))
        if (res.id != OV_DISMISSED) apply_menu_id(res.id);
    while (overlay_take_tag(TAG_RAIL_FOLDER, &res)) {
        if (res.id == RM_EDIT && rail_menu_folder[0]) page_folders_edit(rail_menu_folder);
        else if (res.id == RM_MANAGE) page_folders_open();
    }
    while (overlay_take_tag(TAG_LANG_MENU, &res))
        if (res.id != OV_DISMISSED) router_set_language(g_ui.rt, app_lang_tag(res.id));
    while (overlay_take_tag(TAG_LOGOUT_CONFIRM, &res))
        if (res.id == OV_DLG_OK) router_logout(g_ui.rt);
}

void page_rail(cui_ctx *ui) {
    hover_data hd = { 0 };
    static hover_data prev;
    cui_canvas_result res = cui_canvas(ui, "rail", CUI_PX(76), CUI_FILL, paint_rail, &prev, sizeof prev);
    hd.mouse = res.mouse;
    hd.hovered = res.hovered;
    prev = hd;   /* 悬停态下一帧生效（canvas 结果来自上一帧布局） */
    if (res.hovered && cui_mouse_clicked(ui, CUI_MOUSE_RIGHT) && bridge_folders_supported(g_ui.b)) {   /* 右键：分组菜单 */
        int ns = slot_count(res.rect.h);
        for (int slot = 0; slot < ns; slot++) {
            if (!in_rect(res.mouse, rail_btn_rect(slot, res.rect.h))) continue;
            int f = slot_folder(slot);
            const vm_chat_list *cl = bridge_chat_list(g_ui.b);
            static ov_item it[2];
            int n = 0;
            rail_menu_folder[0] = 0;
            if (f >= F_CUSTOM0 && f - F_CUSTOM0 < cl->nfolders) {
                snprintf(rail_menu_folder, sizeof rail_menu_folder, "%s", cl->folders[f - F_CUSTOM0].id);
                it[n++] = (ov_item){ .label = TR(v4FolderEditTitle), .icon = "pencil", .id = RM_EDIT };
            }
            it[n++] = (ov_item){ .label = TR(v4SetFolders), .icon = "folder", .id = RM_MANAGE };
            overlay_menu_at(TAG_RAIL_FOLDER, it, n, res.rect.x + res.mouse.x, res.rect.y + res.mouse.y, false);
            break;
        }
    }
    if (res.clicked) {
        int nslot = slot_count(res.rect.h);
        for (int i = -1; i <= nslot; i++) {
            int slot = i == nslot ? RAIL_SETTINGS : i;
            if (!in_rect(res.mouse, rail_btn_rect(slot, res.rect.h))) continue;
            if (slot >= 0 && slot != RAIL_SETTINGS) chat_list_select_folder(slot_folder(slot));
            else if (slot == RAIL_SETTINGS) open_app_menu(RECT(res.rect.x + 4, res.rect.y + res.rect.h - 8 - 58, 68, 58));
            else page_friends_menu(RECT(res.rect.x + 4, res.rect.y + 8, 68, 39));   /* 联系人菜单（022 T040；不支持时仍是演示提示） */
        }
    }
}
