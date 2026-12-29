/* 自定义会话分组管理（弹窗，参照 iOS V4FolderSettingsPage / V4FolderEditorPage）。
 * 列表：我的分组（点行编辑、上移 / 下移排序）与“新建分组”；编辑：名称、图标、包含的聊天类型、排除条件、
 * 指定会话与排除会话（进选择页勾选）、保存、删除（二次确认）。命令都经 bridge_folder_*，不做乐观更新：
 * 结果到了才关闭编辑页（失败给提示、留在编辑页）。入口：分组栏右键、应用菜单“聊天分组”。
 * 服务端合同见 bridge_folders.c（排序是单独的 order 接口，不是 update 的字段）。 */
#include "pages.h"
#include "i18n/i18n.h"
#include "theme/palette.h"
#include "theme/typography.h"
#include "ui/controls.h"
#include "ui/geom.h"
#include "ui/idlist.h"
#include "ui/overlay.h"
#include "ui/text.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define TAG_FOLDER_DELETE 150

enum { SCR_NONE, SCR_LIST, SCR_EDIT, SCR_PICK_INC, SCR_PICK_EXC };
enum { AW_NONE, AW_SAVE, AW_DELETE, AW_REORDER };

static int scr = SCR_NONE;
static int await = AW_NONE;
static char edit_id[128];       /* 空 = 新建 */
static char name[128], emoji[96];
static int types, excl;
static char *inc[BRIDGE_FOLDER_ROOMS_MAX], *exc[BRIDGE_FOLDER_ROOMS_MAX];
static int ninc, nexc;
static bool tried;

#define ids_clear idl_clear
#define ids_has idl_has
static void ids_toggle(char **a, int *n, const char *id) { idl_toggle(a, n, BRIDGE_FOLDER_ROOMS_MAX, id); }
static void ids_load(char **a, int *n, const char *const *src, int cnt) { idl_load(a, n, BRIDGE_FOLDER_ROOMS_MAX, src, cnt); }
static int utf8_chars(const char *s) {
    int n = 0;
    for (; s && *s; s++) if (((unsigned char)*s & 0xC0) != 0x80) n++;
    return n;
}

void page_folders_reset(void) {
    scr = SCR_NONE;
    await = AW_NONE;
    edit_id[0] = 0;
    ids_clear(inc, &ninc);
    ids_clear(exc, &nexc);
}
int page_folders_screen(void) { return scr; }

void page_folders_open(void) {
    if (!bridge_folders_supported(g_ui.b)) return;
    scr = SCR_LIST;
}

static const vm_folder *find_folder(const char *id) {
    const vm_chat_list *l = bridge_chat_list(g_ui.b);
    for (int i = 0; id && i < l->nfolders; i++)
        if (strcmp(l->folders[i].id, id) == 0) return &l->folders[i];
    return NULL;
}

static void edit_begin(const char *folder_id) {
    const vm_folder *f = folder_id ? find_folder(folder_id) : NULL;
    snprintf(edit_id, sizeof edit_id, "%s", f ? f->id : "");
    snprintf(name, sizeof name, "%s", f ? f->name : "");
    snprintf(emoji, sizeof emoji, "%s", f && f->emoji ? f->emoji : "");
    types = f ? f->include_types : 0;
    excl = f ? f->exclude_flags : VM_FX_ARCHIVED;   /* 新建默认排除已归档（同 iOS） */
    ids_load(inc, &ninc, f ? f->include_ids : NULL, f ? f->n_include : 0);
    ids_load(exc, &nexc, f ? f->exclude_ids : NULL, f ? f->n_exclude : 0);
    tried = false;
    scr = SCR_EDIT;
}

/* 分组栏右键菜单“编辑分组”：直接进编辑页 */
bool page_folders_edit(const char *folder_id) {
    if (!bridge_folders_supported(g_ui.b) || !find_folder(folder_id)) return false;
    edit_begin(folder_id);
    return true;
}

static void fail_toast(void) { overlay_toast(TR(v4FolderSaveFailed), 0); }

static void take_results(void) {
    ov_result res;
    while (overlay_take_tag(TAG_FOLDER_DELETE, &res)) {
        if (res.id != OV_DLG_OK || !edit_id[0]) continue;
        if (bridge_folder_delete(g_ui.b, edit_id)) await = AW_DELETE;
        else fail_toast();
    }
    int r = bridge_folder_take_result(g_ui.b);
    if (!r) return;
    int a = await;
    await = AW_NONE;
    if (r < 0) {
        fail_toast();
        return;
    }
    if (a == AW_SAVE || a == AW_DELETE) {
        scr = SCR_LIST;
        edit_id[0] = 0;
    }
}

static bool draft_names_ok(void) {
    int n = utf8_chars(name);
    return n >= 1 && n <= BRIDGE_FOLDER_NAME_MAX && utf8_chars(emoji) <= BRIDGE_FOLDER_EMOJI_MAX;
}

static void do_save(void) {
    tried = true;
    bool blank = true;
    for (const char *p = name; *p; p++) if (*p != ' ' && *p != '\t') blank = false;
    if (blank || !draft_names_ok()) return;
    bridge_folder_draft d = { .name = name, .emoji = emoji, .include_types = types, .exclude_flags = excl,
                              .include_ids = (const char *const *)inc, .n_include = ninc,
                              .exclude_ids = (const char *const *)exc, .n_exclude = nexc };
    bool ok = edit_id[0] ? bridge_folder_update(g_ui.b, edit_id, &d) : bridge_folder_create(g_ui.b, &d);
    if (ok) await = AW_SAVE;
    else fail_toast();
}

static void move_folder(int i, int dir) {
    const vm_chat_list *l = bridge_chat_list(g_ui.b);
    int j = i + dir;
    if (j < 0 || j >= l->nfolders || bridge_folder_busy(g_ui.b)) return;
    const char *ids[64];
    if (l->nfolders > 64) return;
    for (int k = 0; k < l->nfolders; k++) ids[k] = l->folders[k].id;
    const char *t = ids[i];
    ids[i] = ids[j];
    ids[j] = t;
    if (bridge_folders_reorder(g_ui.b, ids, l->nfolders)) await = AW_REORDER;
    else fail_toast();
}

/* ---- 构建 ---- */

static void section(cui_ctx *ui, const char *t) {
    cui_row(ui, .width = CUI_FILL, .pad_left = 20, .pad_right = 20, .pad_top = 12, .pad_bottom = 4) {
        cui_text_ex(ui, t, &(cui_text_opts){ .font = F_SEMI, .size = 14, .color = P.accent, .width = CUI_FILL });
    }
}
static void hint(cui_ctx *ui, const char *t, cui_color col) {
    cui_row(ui, .width = CUI_FILL, .pad_left = 20, .pad_right = 20, .pad_top = 4, .pad_bottom = 4) {
        cui_text_ex(ui, t, &(cui_text_opts){ .font = F_REG, .size = 13, .color = col, .width = CUI_FILL, .line_height = 1.45f });
    }
}
static float avail_h(cui_ctx *ui, float reserve, float cap) {
    float h = cui_viewport_size(ui).y * 0.92f - 56 - reserve;
    return MAX(120.0f, MIN(cap, h));
}

static void summary(const vm_folder *f, char *out, size_t cap) {
    char tmp[96];
    if (f->n_include > 0) {
        TRF(tmp, v4FolderSummaryChats, UI_ARG_INT("count", f->n_include));
        snprintf(out, cap, "%s", tmp);
    }
    else if (f->include_types == 0) snprintf(out, cap, "%s", TR(v4FolderSummaryNone));
    else out[0] = 0;
}

static void build_list(cui_ctx *ui) {
    const vm_chat_list *l = bridge_chat_list(g_ui.b);
    int mx = bridge_folders_max(g_ui.b);
    char t[200];
    hint(ui, TR(v4FoldersHero), P.text2);
    TRF(t, v4FoldersMine, UI_ARG_INT("count", l->nfolders), UI_ARG_INT("max", mx));
    section(ui, t);
    bool busy = bridge_folder_busy(g_ui.b);
    cui_scroll(ui, .id = "fo-scroll", .width = CUI_FILL, .height = CUI_PX(avail_h(ui, 150, 360))) cui_column(ui, .width = CUI_FILL) {
        for (int i = 0; i < l->nfolders; i++) {
            const vm_folder *f = &l->folders[i];
            char title[200], sub[96];
            snprintf(title, sizeof title, "%s%s%s", f->emoji ? f->emoji : "", f->emoji ? " " : "", f->name);
            summary(f, sub, sizeof sub);
            cui_push_id_int(ui, i);
            cui_row(ui, .width = CUI_FILL, .pad_left = 12, .pad_right = 12, .gap = 4, .align = CUI_ALIGN_CENTER) {
                if (ui_button(ui, "fo-open", title, "folder", UI_BTN_TEXT, CUI_FILL, false)) edit_begin(f->id);
                if (sub[0]) cui_text_ex(ui, sub, &(cui_text_opts){ .font = F_REG, .size = 12, .color = P.text3 });
                if (ui_button(ui, "fo-up", TR(v4FolderMoveUp), NULL, UI_BTN_TEXT, CUI_FIT, busy || i == 0)) move_folder(i, -1);
                if (ui_button(ui, "fo-down", TR(v4FolderMoveDown), NULL, UI_BTN_TEXT, CUI_FIT, busy || i == l->nfolders - 1)) move_folder(i, 1);
            }
            cui_pop_id(ui);
        }
    }
    hint(ui, TR(v4FoldersDragFooter), P.text3);
    cui_row(ui, .width = CUI_FILL, .pad_left = 20, .pad_right = 20, .pad_top = 8, .pad_bottom = 16, .justify = CUI_JUSTIFY_END) {
        if (ui_button(ui, "fo-new", TR(v4FoldersNew), "plus", UI_BTN_ACCENT, CUI_FIT, busy)) {
            if (l->nfolders >= mx) {
                char m[160];
                TRF(m, v4FolderLimitReached, UI_ARG_INT("max", mx));
                overlay_toast(m, 0);
            } else edit_begin(NULL);
        }
    }
}

static void check_row(cui_ctx *ui, const char *id, const char *label, int *bits, int bit) {
    bool on = (*bits & bit) != 0;
    cui_row(ui, .width = CUI_FILL, .pad_left = 20, .pad_right = 20) {
        if (ui_checkbox(ui, id, label, &on, false)) *bits = on ? (*bits | bit) : (*bits & ~bit);
    }
}

static void build_edit(cui_ctx *ui) {
    int nc = utf8_chars(name), ec = utf8_chars(emoji);
    char nerr[128] = "", eerr[96] = "";
    if (nc > BRIDGE_FOLDER_NAME_MAX) TRF(nerr, v4FolderErrorNameLong, UI_ARG_INT("max", BRIDGE_FOLDER_NAME_MAX));
    else {
        bool blank = true;
        for (const char *p = name; *p; p++) if (*p != ' ' && *p != '\t') blank = false;
        if (tried && blank) snprintf(nerr, sizeof nerr, "%s", TR(v4FolderErrorNameEmpty));
    }
    if (ec > BRIDGE_FOLDER_EMOJI_MAX) snprintf(eerr, sizeof eerr, "%s", TR(v4FolderErrorEmojiLong));
    bool busy = bridge_folder_busy(g_ui.b);
    cui_scroll(ui, .id = "fo-edit-scroll", .width = CUI_FILL, .height = CUI_PX(avail_h(ui, 70, 520))) cui_column(ui, .width = CUI_FILL) {
        cui_row(ui, .width = CUI_FILL, .pad_left = 20, .pad_right = 20, .pad_top = 4) {
            ui_input(ui, "fo-name", name, sizeof name,
                     &(ui_input_opts){ .label = TR(v4FolderName), .placeholder = TR(v4FolderNamePlaceholder), .error = nerr[0] ? nerr : NULL, .autofocus = true });
        }
        cui_row(ui, .width = CUI_FILL, .pad_left = 20, .pad_right = 20, .pad_top = 8) {
            ui_input(ui, "fo-emoji", emoji, sizeof emoji,
                     &(ui_input_opts){ .label = TR(v4FolderIcon), .placeholder = TR(v4FolderIconPlaceholder), .error = eerr[0] ? eerr : NULL });
        }
        section(ui, TR(v4FolderTypes));
        check_row(ui, "fo-t-private", TR(v4FolderTypePrivate), &types, VM_FT_PRIVATE);
        check_row(ui, "fo-t-group", TR(v4FolderTypeGroups), &types, VM_FT_GROUP);
        check_row(ui, "fo-t-unread", TR(v4FolderTypeUnread), &types, VM_FT_UNREAD);
        check_row(ui, "fo-t-customer", TR(v4FolderTypeCustomers), &types, VM_FT_CUSTOMER);
        check_row(ui, "fo-t-muted", TR(v4FolderTypeMuted), &types, VM_FT_MUTED);
        if (!types && !ninc) hint(ui, TR(v4FolderNoInclusion), P.text3);
        section(ui, TR(v4FolderExclude));
        check_row(ui, "fo-x-muted", TR(v4FolderExcludeMuted), &excl, VM_FX_MUTED);
        check_row(ui, "fo-x-read", TR(v4FolderExcludeRead), &excl, VM_FX_READ);
        check_row(ui, "fo-x-archived", TR(v4FolderExcludeArchived), &excl, VM_FX_ARCHIVED);
        section(ui, TR(v4FolderIncludedChats));
        char t[96];
        TRF(t, v4FolderSummaryChats, UI_ARG_INT("count", ninc));
        cui_row(ui, .width = CUI_FILL, .pad_left = 20, .pad_right = 20, .gap = 8, .align = CUI_ALIGN_CENTER) {
            cui_text_ex(ui, t, &(cui_text_opts){ .font = F_REG, .size = 13, .color = P.text2, .width = CUI_FILL });
            if (ui_button(ui, "fo-add-inc", TR(v4FolderAddChats), "plus", UI_BTN_TEXT, CUI_FIT, false)) scr = SCR_PICK_INC;
        }
        hint(ui, TR(v4FolderIncludedFooter), P.text3);
        section(ui, TR(v4FolderExcludedChats));
        TRF(t, v4FolderSummaryChats, UI_ARG_INT("count", nexc));
        cui_row(ui, .width = CUI_FILL, .pad_left = 20, .pad_right = 20, .gap = 8, .align = CUI_ALIGN_CENTER) {
            cui_text_ex(ui, t, &(cui_text_opts){ .font = F_REG, .size = 13, .color = P.text2, .width = CUI_FILL });
            if (ui_button(ui, "fo-add-exc", TR(v4FolderAddExcluded), "plus", UI_BTN_TEXT, CUI_FIT, false)) scr = SCR_PICK_EXC;
        }
    }
    cui_row(ui, .width = CUI_FILL, .pad_left = 20, .pad_right = 20, .pad_top = 8, .pad_bottom = 16, .gap = 10, .justify = CUI_JUSTIFY_END) {
        if (edit_id[0] && ui_button(ui, "fo-delete", TR(v4FolderDelete), "trash", UI_BTN_DANGER, CUI_FIT, busy))
            overlay_dialog(TAG_FOLDER_DELETE, &(ov_dialog){ .title = TR(v4FolderDeleteTitle), .body = TR(v4FolderDeleteMessage),
                                                            .ok = TR(v4FolderDelete), .icon = "trash", .danger = true });
        cui_box(ui, .width = CUI_FILL, .height = CUI_PX(1)) {}
        if (ui_button(ui, "fo-cancel", TR(meCancel), NULL, UI_BTN_TEXT, CUI_FIT, false)) scr = SCR_LIST;
        if (ui_button(ui, "fo-save", TR(meSave), NULL, UI_BTN_ACCENT, CUI_FIT, busy || nc > BRIDGE_FOLDER_NAME_MAX || ec > BRIDGE_FOLDER_EMOJI_MAX)) do_save();
    }
}

static void build_pick(cui_ctx *ui, bool include) {
    const vm_chat_list *l = bridge_chat_list(g_ui.b);
    char **a = include ? inc : exc;
    int *n = include ? &ninc : &nexc;
    char t[96];
    TRF(t, v4FolderPickerSelected, UI_ARG_INT("count", *n));
    hint(ui, t, P.text2);
    int shown = 0;
    cui_scroll(ui, .id = "fo-pick-scroll", .width = CUI_FILL, .height = CUI_PX(avail_h(ui, 80, 440))) cui_column(ui, .width = CUI_FILL) {
        for (int i = 0; i < l->count; i++) {
            const vm_chat *c = &l->rows[i];
            if (c->type == VM_ROOM_SAVED) continue;
            shown++;
            bool on = ids_has(a, *n, c->id);
            cui_push_id_int(ui, i);
            cui_row(ui, .width = CUI_FILL, .pad_left = 20, .pad_right = 20) {
                if (ui_checkbox(ui, "fo-pick", c->name, &on, !on && *n >= BRIDGE_FOLDER_ROOMS_MAX)) ids_toggle(a, n, c->id);
            }
            cui_pop_id(ui);
        }
        if (!shown) hint(ui, TR(v4FolderPickerEmpty), P.text3);
    }
    cui_row(ui, .width = CUI_FILL, .pad_left = 20, .pad_right = 20, .pad_top = 8, .pad_bottom = 16, .justify = CUI_JUSTIFY_END) {
        if (ui_button(ui, "fo-pick-done", TR(groupdirInviteClose), NULL, UI_BTN_ACCENT, CUI_FIT, false)) scr = SCR_EDIT;
    }
}

void page_folders(cui_ctx *ui) {
    if (scr != SCR_NONE && !bridge_folders_supported(g_ui.b)) page_folders_reset();
    take_results();
    if (scr == SCR_NONE) return;
    const char *title = scr == SCR_LIST ? TR(v4SetFolders) : scr == SCR_EDIT ? (edit_id[0] ? TR(v4FolderEditTitle) : TR(v4FolderNewTitle))
                      : scr == SCR_PICK_INC ? TR(v4FolderIncludedChats) : TR(v4FolderExcludedChats);
    static const char *const IDS[] = { "", "fo-list", "fo-edit", "fo-pick-inc", "fo-pick-exc" };
    bool open = true, back = false;
    int s = scr;
    if (!overlay_modal_begin_ex(ui, IDS[s], title, 480, &open, false, s == SCR_LIST ? NULL : &back)) {
        if (!open) page_folders_reset();   /* Esc 在 begin 里就关掉了 */
        return;
    }
    cui_column(ui, .width = CUI_FILL) {
        if (s == SCR_LIST) build_list(ui);
        else if (s == SCR_EDIT) build_edit(ui);
        else build_pick(ui, s == SCR_PICK_INC);
    }
    overlay_modal_end(ui);
    if (!open && scr == s) page_folders_reset();
    else if (back && scr == s) scr = s == SCR_EDIT ? SCR_LIST : SCR_EDIT;
}
