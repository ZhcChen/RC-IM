/* 二维码展示与保存：我的二维码（friends.c）与群二维码（groups.c）共用的绘制、“保存图片”（另存为对话框 + PNG 编码）
 * 与群二维码弹窗。内容经 cc_qr_matrix 编成模块矩阵；保存复用会话页的文件能力表（page_chat_file_ops），测试可替换。 */
#include "pages.h"
#include "i18n/i18n.h"
#include "theme/palette.h"
#include "theme/typography.h"
#include "ui/controls.h"
#include "ui/editor_view.h"
#include "ui/geom.h"
#include "ui/icon.h"
#include "ui/overlay.h"
#include "ui/qr_png.h"
#include "ui/text.h"
#include "ui/widgets.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void page_qrcode_draw_code(cui_ctx *ui, cui_rect b, const uint8_t *mods, int n) {
    cui_draw_shadow(ui, b, CUI_CORNERS(16), 12, 0, V2(0, 3), CUI_RGBA(0x0000001a));
    cui_draw_rect(ui, b, CUI_CORNERS(16), CUI_RGB(0xffffff));
    if (n <= 0) return;
    float cell = b.w / (float)(n + 8), inset = 4 * cell;   /* 四周各 4 个模块的静区 */
    for (int y = 0; y < n; y++)
        for (int x = 0; x < n; x++)
            if (mods[y * n + x])
                cui_draw_rect(ui, RECT(b.x + inset + x * cell, b.y + inset + y * cell, cell + 0.3f, cell + 0.3f), CUI_CORNERS(0), CUI_RGB(0x111111));
    float qx = b.x + b.w / 2, qy = b.y + b.h / 2;
    cui_draw_rect(ui, RECT(qx - 20, qy - 20, 40, 40), CUI_CORNERS(10), CUI_RGB(0xffffff));
    cui_draw_circle(ui, V2(qx, qy), 15, P.accent);
    icon_c(ui, "send", RECT(qx - 15, qy - 15, 30, 30), 16, CUI_RGB(0xffffff));
}

static bool has_png_ext(const char *p) {
    size_t n = strlen(p);
    return n >= 4 && (p[n - 4] == '.') && (p[n - 3] | 32) == 'p' && (p[n - 2] | 32) == 'n' && (p[n - 1] | 32) == 'g';
}
/* 弹另存为对话框并把 text 的二维码存成 PNG；取消不提示，成功 / 失败给提示条。返回是否写入了文件 */
bool page_qrcode_save_image(const char *text, const char *default_name) {
    char out[1100];
    if (!text || !text[0]) return false;
    if (!page_chat_file_ops()->save_as(default_name ? default_name : "chatly-qr.png", out, sizeof out - 5)) return false;   /* 取消 */
    if (!has_png_ext(out)) strcat(out, ".png");
    bool ok = ui_qr_png_save(text, out);
    overlay_toast(ok ? TR(v4QrSaved) : TR(v4QrSaveFailed), 0);
    return ok;
}

/* ---- 群二维码弹窗 ---- */
#define QR_SIZE 220.0f
static bool shown;
static char title[160], name[160], hint[160];
static char *content;
static uint8_t mods[CC_QR_MATRIX_MAX];
static int mods_n;

void page_qrcode_reset(void) {
    shown = false;
    free(content);
    content = NULL;
    mods_n = 0;
}
bool page_qrcode_is_open(void) { return shown; }

void page_qrcode_show(const char *t, const char *n, const char *text, const char *h) {
    if (!text || !text[0]) return;
    free(content);
    content = strdup(text);
    snprintf(title, sizeof title, "%s", t ? t : "");
    snprintf(name, sizeof name, "%s", n ? n : "");
    snprintf(hint, sizeof hint, "%s", h ? h : "");
    if (!content || cc_qr_matrix(content, mods, sizeof mods, &mods_n) != 0) mods_n = 0;
    shown = content != NULL;
}

typedef struct { const char *name, *hint; const uint8_t *mods; int n; } qrc_paint;
static void paint_card(cui_ctx *ui, cui_rect r, void *user) {
    const qrc_paint *d = user;
    float cx = r.x + r.w / 2;
    float tw = MIN(text_w(ui, F_SEMI, 17, d->name, -1), r.w - 40);
    draw_line_ell(ui, F_SEMI, 17, cx - tw / 2, r.y + 4, 24, P.text, d->name, r.w - 40);
    cui_rect b = RECT(cx - QR_SIZE / 2, r.y + 40, QR_SIZE, QR_SIZE);
    page_qrcode_draw_code(ui, b, d->mods, d->n);
    float hw = MIN(text_w(ui, F_REG, 13, d->hint, -1), r.w - 40);
    draw_line_ell(ui, F_REG, 13, cx - hw / 2, b.y + QR_SIZE + 14, 18, P.text2, d->hint, r.w - 40);
}

static cui_rect save_rect;
bool page_qrcode_debug_save_rect(cui_rect *out) {
    if (!shown || save_rect.w <= 0) return false;
    *out = save_rect;
    return true;
}
void page_qrcode(cui_ctx *ui) {
    if (!shown) return;
    bool open = true;
    if (!overlay_modal_begin(ui, "qr-modal", title, 400, &open, false)) {
        if (!open) page_qrcode_reset();
        return;
    }
    static qrc_paint pd;
    pd.name = name;
    pd.hint = hint;
    pd.mods = mods;
    pd.n = mods_n;
    cui_column(ui, .width = CUI_FILL, .pad_top = 8, .pad_bottom = 8) {
        cui_canvas(ui, "qr-card", CUI_FILL, CUI_PX(40 + QR_SIZE + 40), paint_card, &pd, sizeof pd);
    }
    cui_row(ui, .width = CUI_FILL, .pad_left = 20, .pad_right = 20, .pad_bottom = 16, .gap = 10, .justify = CUI_JUSTIFY_CENTER) {
        if (ui_button(ui, "qr-copy", TR(textEntityCopyLink), "link", UI_BTN_TEXT, CUI_FIT, false)) {
            ed_clipboard cb = ui_clipboard(ui);
            if (cb.set_text) cb.set_text(cb.user, content);
            overlay_toast(TR(v4GrpLinkCopied), 0);
        }
        if (ui_button(ui, "qr-save", TR(v4QrSaveImage), "download", UI_BTN_ACCENT, CUI_FIT, mods_n <= 0)) page_qrcode_save_image(content, "chatly-group-qr.png");
        save_rect = cui_last_rect(ui);
    }
    overlay_modal_end(ui);
    if (!open) page_qrcode_reset();
}
